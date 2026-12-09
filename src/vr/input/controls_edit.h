// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: Boto VR's PadEdit (Source/Core/VideoCommon/VR/FrameUI/PadEdit.*, f0bafa0d4d, Share Buttons
// included) over PSXR's bindings: the swap, the listening, the countdown, the same answers.

#pragma once

#include <string>
#include <vector>

#include "vr/input/bindings.h"

// Edit Controls: the control that waits for a press, and what a press does to the table. No
// OpenXR and no store here (unit tested); the shell gives it the controllers and writes the table.
namespace PSXR::VR::Input
{
class ControlsEdit
{
public:
  // It listens this long, the last three seconds of it with a countdown.
  static constexpr float QUIET_SECONDS = 3.0f;
  static constexpr float LISTEN_SECONDS = 6.0f;

  enum class Event
  {
    None,
    Changed,    // TakeChanges() has them
    Cancelled,  // everything is as it was
  };

  void Begin(Profile profile, PadFamily family, Bindings bindings);
  // It listens, or stops listening when it did already for this one.
  void Choose(PadTarget target);
  Event Cancel();
  // One frame. `on_cancel`: the pointer is on Cancel (its trigger or A cancels).
  Event Update(const ControllerState& controllers, float seconds, bool on_cancel);
  // A button pressed while it listens.
  Event Press(Source source);

  bool IsListening() const { return m_listening != PadTarget::None; }
  PadTarget GetListening() const { return m_listening; }
  // 3, 2, 1 before it stops listening; 0 before that.
  int GetCountdown() const { return m_countdown; }
  Profile GetProfile() const { return m_profile; }
  PadFamily GetFamily() const { return m_family; }
  const Bindings& GetBindings() const { return m_bindings; }
  std::vector<PadTarget> TakeChanges();

  // Share Buttons. Off: a button pressed for a control leaves the control that had it (swapped).
  // On: it is added to the control's buttons, and the others keep theirs; one the control has
  // already is taken off it, unless it is the last. Kept by Begin.
  void SetShareButtons(bool on) { m_share_buttons = on; }
  bool GetShareButtons() const { return m_share_buttons; }

private:
  Event Swap(PadTarget target, Source source);
  Event Share(PadTarget target, Source source);
  void Change(PadTarget target, std::vector<Source> sources);
  Event Stop(Event event);

  Profile m_profile = Profile::Frame;
  PadFamily m_family = PadFamily::DualShock;
  Bindings m_bindings;
  PadTarget m_listening = PadTarget::None;
  int m_countdown = 0;
  float m_seconds = 0.0f;
  // Down when it started: not an answer.
  bool m_started = false;
  std::vector<bool> m_held;
  std::array<bool, 2> m_trigger_on{};
  std::array<bool, 2> m_grip_on{};
  std::vector<PadTarget> m_changes;
  bool m_share_buttons = false;
};

// What to do while a control waits: "Press a Button…", with the countdown ("Press a Button… 2").
std::string GetPrompt(const ControlsEdit& edit);
}  // namespace PSXR::VR::Input
