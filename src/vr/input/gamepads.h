// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: gamepads beside the headset's controllers in VR. EchoGuard is Azahar VR's
// (src/frame_xr/input/gamepads.*); the merge after Boto VR's GamepadMerge.

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "vr/input/pad_filter.h"

// The host posts what every connected gamepad holds (GamepadBox, the thread that polls them); the
// shell takes it once a frame and Gamepads makes the game's buttons, the shortcuts and the VR
// menu's input of it (the XR thread). No SDL, no clock.
//
// A gamepad has the Steam Frame controllers' buttons whatever headset is worn: A, B, X and Y by
// place, View (Back, Create, Minus) the modifier, Menu (Start, Options, Plus) held for the VR menu.
namespace PSXR::VR::Input
{
struct GamepadState
{
  std::string device;     // "SDL-0": the host's name for it while it is connected
  uint32_t instance = 0;  // another one each time a gamepad connects
  std::string name;
  uint16_t vendor = 0;
  uint16_t product = 0;
  int type = 0;                // SDL_GamepadType
  bool nintendo = false;       // A is on the right: the VR menu goes by the labels
  bool steam_virtual = false;  // Steam's copy of a controller
  // It may play: nothing it has is bound by hand under Settings, Controllers (InputManager::
  // SetAutoPads). One that is bound keeps its bindings; here it only works the VR menu.
  bool plays = true;
  // What it holds, on the Frame's two hands (vr_shell.cpp Controllers): A, B, X, Y (by place) and
  // Menu on the right, View and the D-Pad on the left.
  ControllerState held;
  // Bit(...) of what went down on each hand since the last Take, so that a tap between two frames
  // is not lost.
  uint32_t pressed[2] = {0, 0};
};

class GamepadBox
{
public:
  // Every connected gamepad (none: none are connected, or the host has them for itself).
  void Post(std::vector<GamepadState> pads);
  // `out`: as last posted.
  void Take(std::vector<GamepadState>* out);

  // What the shell shows, for the thread that polls: the VR menu is open (the gamepads' bindings
  // rest), and the gamepads are the game's or the menu's, not a window's.
  std::atomic<bool> menu_open{false};
  std::atomic<bool> taken{false};
  // Gamepads::InUse, for the rumble.
  void SetInUse(const std::string& device);
  bool IsInUse(const std::string& device);

private:
  std::mutex m_mutex;
  std::vector<GamepadState> m_pads;
  std::string m_in_use;
};
// The app's one.
GamepadBox& TheGamepads();

// The buttons of both hands, the left one's Bit(...) and above them the right one's, a trigger
// pulled as a button.
using ButtonMask = uint64_t;
ButtonMask MaskOf(const ControllerState& controllers);

// Azahar VR's: Steam shows its own virtual gamepad (28de:11ff) for the headset's controllers as
// well as for a real gamepad. While it is not known which, a press that comes with the same press
// of `others` is kept away; three that all did: an echo, and nothing of it counts. Three on its
// own: a real one.
class EchoGuard
{
public:
  static constexpr int64_t WINDOW_NS = 80'000'000;
  static constexpr int VERDICT_PRESSES = 3;

  enum class Verdict
  {
    Unknown,
    Real,
    Echo,
  };

  // One frame. Returns which of the pad's buttons count now.
  ButtonMask Filter(ButtonMask others, ButtonMask pad, int64_t now_ns);
  Verdict GetVerdict() const { return m_verdict; }

private:
  Verdict m_verdict = Verdict::Unknown;
  int m_coincident = 0;
  int m_independent = 0;
  ButtonMask m_pad_prev = 0;
  ButtonMask m_others_prev = 0;
  ButtonMask m_passing = 0;                // presses that count
  std::array<int64_t, 64> m_others_ns{};   // the others' last press, 0 none
  std::array<int64_t, 64> m_pending_ns{};  // a press of the pad waiting, 0 none
};

// What the gamepads hold for the VR menu, all of them as one.
struct MenuPad
{
  bool accept = false;   // A (by its label)
  bool back = false;     // B
  bool options = false;  // X
  bool up = false;
  bool down = false;
  bool left = false;
  bool right = false;
  bool prev_tab = false;  // the bumpers
  bool next_tab = false;
  bool menu = false;
  bool view = false;
  float stick[2][2] = {};  // left, right: x, y (up is +1)
};

// What a kind of gamepad is set to.
struct GamepadSettings
{
  PadConfig pad;
  bool use = true;                // Use This Device: off, it only works a VR menu that is open
  std::vector<Source> open_menu;  // Open Menu: any of these (and Menu held, always)
};

class Gamepads
{
public:
  // Two gamepads (one that SDL shows twice, say) ask for the same shortcut together: once.
  static constexpr int64_t SAME_EVENT_NS = 150'000'000;

  struct Output
  {
    PadOutput game;
    MenuPad menu;
    bool any = false;  // a gamepad counts
  };
  using SettingsFor = std::function<GamepadSettings(const GamepadState& pad)>;

  // The settings of every gamepad again (the store or the console changed).
  void Refresh() { m_refresh = true; }
  // One frame. `headset`: what its controllers hold; `frame_controllers`: they are the Steam
  // Frame's (Steam shows them as gamepads too). `blocked`: the VR menu is open.
  Output Update(const std::vector<GamepadState>& pads, const ControllerState& headset,
                bool frame_controllers, const SettingsFor& settings, int64_t now_ns, bool blocked);
  // Nothing held counts any more.
  void Reset();
  // The ones that count (Edit Controls' list): not the headset's controllers as Steam shows them.
  const std::vector<GamepadState>& Connected() const { return m_connected; }
  // The gamepad (its device) that played last; "" when the headset's controllers did.
  const std::string& InUse() const { return m_in_use; }

private:
  struct Pad
  {
    uint32_t instance = 0;
    PadFilter filter;
    EchoGuard echo;
    GamepadSettings settings;
    bool fresh = true;  // what it holds as it comes is no press
    bool open_menu_down = true;
  };

  std::vector<Pad> m_pads;
  std::vector<GamepadState> m_connected;
  std::string m_in_use;
  std::array<int64_t, 9> m_event_ns{};
  bool m_refresh = true;
};

// `b` beside `a`: every button of both, the stick pushed further, every event.
void MergeInto(const PadOutput& b, PadOutput* a);

// Valve's own gamepads (a Steam Deck, a Steam Controller); every other 28de product is the Steam
// Frame's controllers as Steam shows them, which the headset gives already, but 28de:11ff, which
// can be either.
bool IsValveGamepad(uint16_t vendor, uint16_t product);
bool IsBareSteamPad(uint16_t vendor, uint16_t product);
}  // namespace PSXR::VR::Input
