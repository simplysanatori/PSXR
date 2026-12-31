// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// PSXR: structure from Boto VR Source/Common/VR/PadFilter.* (51cf92b46c), rewritten for PSXR's
// rules (docs/CONTROLS.md); ChordLatch is copied.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "libretro.h"
#include "vr/input/chord_latch.h"

// Between the headset's controllers and the libretro joypad. No OpenXR, no clock: the caller reads
// the actions into a ControllerState and passes the time. See docs/CONTROLS.md.
//
// One modifier holds the shortcuts: View on the Frame, Menu on Quest and XR Elite. Tapped alone it
// sends its own button (Select, Start) as a short pulse when let go. Shortcuts never reach the
// game, and a control used in one stays away from the game until it is let go, even if the
// modifier is let go first. Controls already down when the modifier is pressed stay the game's.
namespace PSXR::VR::Input
{
enum class Profile
{
  Frame,
  Quest,  // Meta Quest and Vive XR Elite
  Gamepad,  // any gamepad (gamepads.h): the Frame's buttons and shortcuts, and a few more
};

constexpr bool HasFrameButtons(Profile profile)
{
  return profile != Profile::Quest;
}

enum class Console
{
  PS1,
  PS2,
  PSP,
};

enum class FaceButtons
{
  ByPosition,  // A Cross, B Circle, X Square, Y Triangle
  // Quest and XR Elite: Triangle on the right controller (B), Circle on the left (Y). Frame: as
  // ByPosition.
  Alternate,
};

enum class Shoulders
{
  TriggersAsL1R1,  // Quest: triggers L1 and R1, grips L2 and R2 (default)
  TriggersAsL2R2,  // Quest: triggers L2 and R2, grips L1 and R1. The Frame ignores it.
};

enum class LeftStickMode
{
  Auto,   // D-pad while `game_pad_digital`, the stick otherwise
  Stick,
  DPad,
};

// Whether the left stick is the D-pad now.
constexpr bool LeftStickIsDPad(LeftStickMode mode, bool game_pad_digital)
{
  return mode == LeftStickMode::DPad || (mode == LeftStickMode::Auto && game_pad_digital);
}

// Menu then L3: what to keep for the game so the left stick becomes the other one. Auto if that
// gives it already.
constexpr LeftStickMode OtherLeftStick(LeftStickMode mode, bool game_pad_digital)
{
  const bool dpad = !LeftStickIsDPad(mode, game_pad_digital);
  if (dpad == game_pad_digital)
    return LeftStickMode::Auto;
  return dpad ? LeftStickMode::DPad : LeftStickMode::Stick;
}

// One button of a hand. The bits are the order of `Control`.
enum Control : int
{
  kA,
  kB,
  kX,
  kY,
  kBumper,
  kTrigger,  // the trigger's click, for controllers that have one: the analog value counts too
  kGrip,     // the same
  kStick,    // the stick's click (L3, R3)
  kDpadUp,
  kDpadDown,
  kDpadLeft,
  kDpadRight,
  kView,
  kMenu,
  // A gamepad's other buttons (gamepads.h). They have a job only where Edit Controls gives them one.
  kGuide,
  kMisc,
  kTouchpad,
  kPaddle1,
  kPaddle2,
  kPaddle3,
  kPaddle4,
  kNumControls,
};

constexpr uint32_t Bit(Control control)
{
  return 1u << control;
}

// A, B, X, Y, View, Menu and the D-Pad (and a gamepad's others): there is one of each (the bumpers, triggers, grips
// and sticks are a pair). Which hand the shell reads it on does not matter.
constexpr bool IsOneOf(Control control)
{
  return control != kBumper && control != kTrigger && control != kGrip && control != kStick;
}

// The game's controls that can be given something else. The PSP's L and R are L1 and R1 here.
enum class PadTarget : int
{
  None = -1,
  Cross,
  Circle,
  Square,
  Triangle,
  L1,
  R1,
  L2,
  R2,
  L3,
  R3,
  Select,
  Start,
  Up,
  Down,
  Left,
  Right,
  OpenMenu,  // a gamepad's button for the VR menu (gamepad_store.h): no control of the game's
  Count,
};

constexpr std::size_t NUM_PAD_TARGETS = static_cast<std::size_t>(PadTarget::Count);

// A button of the headset's controllers.
struct Source
{
  int hand = 0;  // 0 left, 1 right
  Control control = kA;
  bool operator==(const Source&) const = default;
};

// What presses each target: any of its buttons. A button may be on several targets.
struct Bindings
{
  std::array<std::vector<Source>, NUM_PAD_TARGETS> on;

  std::vector<Source>& operator[](PadTarget target) { return on[static_cast<std::size_t>(target)]; }
  const std::vector<Source>& operator[](PadTarget target) const
  {
    return on[static_cast<std::size_t>(target)];
  }
  bool operator==(const Bindings&) const = default;
};

struct PadConfig
{
  Profile profile = Profile::Frame;
  Console console = Console::PS1;
  FaceButtons face_buttons = FaceButtons::ByPosition;
  Shoulders shoulders = Shoulders::TriggersAsL1R1;
  LeftStickMode left_stick = LeftStickMode::Auto;
  // For Auto: the game's own controller is digital (a PS1 or PS2 game with Analog off, a PSP game
  // that never uses the stick).
  bool game_pad_digital = false;
  // What presses each of the game's controls (bindings.h); none: DefaultBindings(profile, the
  // console's pad), docs/CONTROLS.md.
  std::optional<Bindings> bindings;
};

struct HandState
{
  uint32_t buttons = 0;  // Bit(...) of what is down
  float trigger = 0.0f;  // 0 to 1
  float grip = 0.0f;     // 0 to 1
  float stick_x = 0.0f;  // -1 (left) to 1, up is +1 on y
  float stick_y = 0.0f;
};

struct ControllerState
{
  HandState left;
  HandState right;
};

// One frame of what the game and the shell are to get. Each event is true for the frame it
// happens in.
struct PadEvents
{
  bool open_menu = false;
  bool stop = false;
  bool quick_save = false;
  bool quick_load = false;
  bool fast_forward = false;
  bool stereo_or_immersive = false;
  bool reset_view = false;
  bool vr_or_flat = false;
  bool left_stick_mode_toggle = false;
  // View is held toward the stop: 0 until it has been held half the time, then up to 1.
  float stopping = 0.0f;
  // Frame: that hand's grip is down: it moves the screen, and its stick and the D-Pad stay away
  // from the game.
  bool move_screen[2] = {false, false};
};

struct PadOutput
{
  // Bit (1 << RETRO_DEVICE_ID_JOYPAD_*) of every button down.
  uint32_t joypad = 0;
  // RETRO_DEVICE_INDEX_ANALOG_LEFT and RIGHT, -32767 to 32767, down and right positive.
  int16_t left_x = 0;
  int16_t left_y = 0;
  int16_t right_x = 0;
  int16_t right_y = 0;
  PadEvents events;
};

constexpr uint32_t JoypadBit(unsigned id)
{
  return 1u << id;
}

class PadFilter
{
public:
  static constexpr int64_t MENU_HOLD_NS = 1'000'000'000;
  static constexpr int64_t STOP_NS = 1'500'000'000;
  static constexpr int64_t QUICK_LOAD_NS = 500'000'000;
  // A tap reaches the game as a press this long: three frames of a 30 fps game.
  static constexpr int64_t PULSE_NS = 100'000'000;
  static constexpr float PRESS_ON = 0.55f;   // analog trigger and grip
  static constexpr float PRESS_OFF = 0.40f;
  static constexpr float STICK_AS_DPAD_ON = 0.5f;
  static constexpr float STICK_AS_DPAD_OFF = 0.35f;

  PadFilter();

  void SetConfig(const PadConfig& config);
  const PadConfig& Config() const { return m_config; }
  // Frame: the hand whose grip holds the game's screen (vr/shell/screen_grab.h), -1 none. Only
  // then are its stick and the D-Pad kept from the game (Azahar VR's mapper: while dragging).
  void SetScreenHeld(int hand) { m_screen_held = hand; }

  // One frame, `now_ns` from any steady clock. `blocked`: the VR menu has the controllers: the
  // game gets nothing, and what is down when it closes stays away until let go.
  PadOutput Update(const ControllerState& controllers, int64_t now_ns, bool blocked);

  // The session lost focus: nothing held counts any more. The config stays.
  void Reset();

  // After a switch between VR and Flat: both bumpers, View and Menu read as up until all have been
  // let go (ChordLatch). A new filter starts without it.
  void ArmVrFlatLatch() { m_chord.Arm(); }

private:
  enum class Action
  {
    QuickSave,
    QuickLoad,
    FastForward,
    Stereo,
    ResetView,
    StickToggle,
    Select,
  };
  struct Chord
  {
    int hand;
    Control control;
    Action action;
  };
  // View or Menu: tap, hold.
  struct Key
  {
    bool down = false;
    bool used = false;   // a chord or another press came in: no tap
    bool fired = false;  // its hold happened
    int64_t since = 0;
  };

  using Down = std::array<std::array<bool, kNumControls>, 2>;

  void RunChords(const Down& down, int64_t now_ns, bool modifier_down, Key* modifier,
                 PadEvents* events);

  PadConfig m_config;
  ChordLatch m_chord;
  bool m_blocked = false;
  Down m_prev{};
  std::array<bool, 2> m_trigger_on{};
  std::array<bool, 2> m_grip_on{};
  int m_screen_held = -1;
  std::array<std::array<bool, 4>, 2> m_stick_dir{};  // up, down, left, right as a D-pad

  Key m_view;
  Key m_menu;
  // A tap of View or Menu reaches the game as a press of every control that has it (Select and
  // Start by default) until then. Quest's Menu then A is Select's.
  int64_t m_view_until = 0;
  int64_t m_menu_until = 0;
  int64_t m_select_until = 0;
  // The config's bindings, or the defaults.
  Bindings m_bindings;

  bool m_modifier_was_down = false;
  Down m_ignored{};
  Down m_claimed{};
  int64_t m_load_since = 0;
  bool m_load_done = false;

  Down m_swallowed{};
  std::array<bool, 2> m_stick_swallowed{};
};
}  // namespace PSXR::VR::Input
