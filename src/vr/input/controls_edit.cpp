// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: Boto VR's PadEdit::Press, Share, Update (PadEdit.cpp, f0bafa0d4d) over PSXR's bindings.

#include "vr/input/controls_edit.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "vr/input/gamepad_store.h"

namespace PSXR::VR::Input
{
namespace
{
// What can listen: the pad's controls, and Open Menu on a gamepad.
std::vector<PadTarget> Targets(Profile profile, PadFamily family)
{
  return profile == Profile::Gamepad ? GetGamepadTargets(family) : GetTargets(family);
}

bool Contains(const std::vector<Source>& sources, Source source)
{
  return std::ranges::find(sources, source) != sources.end();
}
}  // namespace

void ControlsEdit::Begin(Profile profile, PadFamily family, Bindings bindings)
{
  m_profile = profile;
  m_family = family;
  m_bindings = std::move(bindings);
  m_listening = PadTarget::None;
  m_countdown = 0;
  m_changes.clear();
}

void ControlsEdit::Choose(PadTarget target)
{
  const PadTarget before = m_listening;
  Stop(Event::None);
  const std::vector<PadTarget> targets = Targets(m_profile, m_family);
  if (target == before || std::ranges::find(targets, target) == targets.end())
    return;
  m_listening = target;
}

ControlsEdit::Event ControlsEdit::Cancel()
{
  return IsListening() ? Stop(Event::Cancelled) : Event::None;
}

ControlsEdit::Event ControlsEdit::Stop(Event event)
{
  m_listening = PadTarget::None;
  m_countdown = 0;
  m_seconds = 0.0f;
  m_started = false;
  return event;
}

ControlsEdit::Event ControlsEdit::Update(const ControllerState& controllers, float seconds,
                                         bool on_cancel)
{
  if (!IsListening())
    return Event::None;

  // What is down of what can be given, the trigger and the grip by their value.
  const std::vector<Source>& listenable = GetListenable(m_profile);
  const std::array<const HandState*, 2> hands{&controllers.left, &controllers.right};
  for (int h = 0; h < 2; ++h)
  {
    const HandState& hand = *hands[static_cast<std::size_t>(h)];
    bool& trigger = m_trigger_on[static_cast<std::size_t>(h)];
    bool& grip = m_grip_on[static_cast<std::size_t>(h)];
    trigger = (hand.buttons & Bit(kTrigger)) != 0 ||
              hand.trigger > (trigger ? PadFilter::PRESS_OFF : PadFilter::PRESS_ON);
    grip = (hand.buttons & Bit(kGrip)) != 0 ||
           hand.grip > (grip ? PadFilter::PRESS_OFF : PadFilter::PRESS_ON);
  }
  const auto down = [&](Source source) {
    const auto on = [&](int h) {
      const HandState& hand = *hands[static_cast<std::size_t>(h)];
      if (source.control == kTrigger)
        return m_trigger_on[static_cast<std::size_t>(h)];
      if (source.control == kGrip)
        return m_grip_on[static_cast<std::size_t>(h)];
      return (hand.buttons & Bit(source.control)) != 0;
    };
    return IsOneOf(source.control) ? on(0) || on(1) : on(source.hand);
  };
  std::vector<bool> now(listenable.size());
  for (std::size_t i = 0; i < listenable.size(); ++i)
    now[i] = down(listenable[i]);
  if (!std::exchange(m_started, true))
  {
    m_held = now;
    return Event::None;
  }

  std::vector<std::size_t> pressed;
  for (std::size_t i = 0; i < now.size(); ++i)
  {
    if (now[i] && !m_held[i])
      pressed.push_back(i);
  }
  m_held = now;
  // On Cancel, the beam's trigger or A is Cancel.
  if (on_cancel)
  {
    for (const std::size_t i : pressed)
    {
      const Control c = listenable[i].control;
      if (c == kTrigger || c == kA)
        return Cancel();
    }
  }
  for (const std::size_t i : pressed)
  {
    if (const Event event = Press(listenable[i]); event != Event::None)
      return event;
  }

  m_seconds += seconds;
  if (m_seconds >= LISTEN_SECONDS)
    return Cancel();
  m_countdown =
      m_seconds >= QUIET_SECONDS ? static_cast<int>(std::ceil(LISTEN_SECONDS - m_seconds)) : 0;
  return Event::None;
}

std::vector<PadTarget> ControlsEdit::TakeChanges()
{
  return std::exchange(m_changes, {});
}

void ControlsEdit::Change(PadTarget target, std::vector<Source> sources)
{
  m_bindings[target] = std::move(sources);
  if (std::ranges::find(m_changes, target) == m_changes.end())
    m_changes.push_back(target);
}

ControlsEdit::Event ControlsEdit::Press(Source source)
{
  if (!IsListening())
    return Event::None;
  // The table's own name for it (A, B, X, Y and the like on either hand).
  if (const std::optional<Source> named = FindSource(m_profile, GetSourceName(m_profile, source)))
    source = *named;
  const PadTarget target = m_listening;
  return m_share_buttons ? Share(target, source) : Swap(target, source);
}

ControlsEdit::Event ControlsEdit::Swap(PadTarget target, Source source)
{
  const std::vector<Source> chosen{source};
  const std::vector<Source> old = m_bindings[target];
  if (old == chosen)
    return Stop(Event::Cancelled);

  // Who had it takes what this one had.
  for (const PadTarget other : Targets(m_profile, m_family))
  {
    if (other == target)
      continue;
    std::vector<Source> sources = m_bindings[other];
    const auto it = std::ranges::find(sources, source);
    if (it == sources.end())
      continue;
    if (sources.size() == 1)
      sources = old;
    else if (old.size() == 1 && !Contains(sources, old.front()))
      *it = old.front();
    else
      sources.erase(it);
    Change(other, std::move(sources));
  }
  Change(target, chosen);
  return Stop(Event::Changed);
}

ControlsEdit::Event ControlsEdit::Share(PadTarget target, Source source)
{
  std::vector<Source> sources = m_bindings[target];
  if (const auto it = std::ranges::find(sources, source); it != sources.end())
  {
    // Pressed again: a mistake taken back. Never the last one.
    if (sources.size() == 1)
      return Stop(Event::Cancelled);
    sources.erase(it);
  }
  else
  {
    sources.push_back(source);
  }
  Change(target, std::move(sources));
  return Stop(Event::Changed);
}

std::string GetPrompt(const ControlsEdit& edit)
{
  if (!edit.IsListening())
    return {};
  std::string text = "Press a Button…";
  if (edit.GetCountdown() > 0)
    text += " " + std::to_string(edit.GetCountdown());
  return text;
}
}  // namespace PSXR::VR::Input
