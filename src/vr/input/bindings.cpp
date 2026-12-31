// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/input/bindings.h"

#include <algorithm>
#include <iterator>
#include <string_view>

#include "libretro.h"
#include "vr/input/gamepad_store.h"
#include "vr/settings_store.h"

namespace PSXR::VR::Input
{
namespace
{
constexpr int LEFT = 0;
constexpr int RIGHT = 1;

struct TargetInfo
{
  PadTarget target;
  const char* token;  // in the store
  const char* name;
  const char* psp_name;  // "" if the PSP has none
  unsigned joypad;
};

constexpr TargetInfo TARGETS[] = {
    {PadTarget::Cross, "cross", "Cross", "Cross", RETRO_DEVICE_ID_JOYPAD_B},
    {PadTarget::Circle, "circle", "Circle", "Circle", RETRO_DEVICE_ID_JOYPAD_A},
    {PadTarget::Square, "square", "Square", "Square", RETRO_DEVICE_ID_JOYPAD_Y},
    {PadTarget::Triangle, "triangle", "Triangle", "Triangle", RETRO_DEVICE_ID_JOYPAD_X},
    {PadTarget::L1, "l1", "L1", "L", RETRO_DEVICE_ID_JOYPAD_L},
    {PadTarget::R1, "r1", "R1", "R", RETRO_DEVICE_ID_JOYPAD_R},
    {PadTarget::L2, "l2", "L2", "", RETRO_DEVICE_ID_JOYPAD_L2},
    {PadTarget::R2, "r2", "R2", "", RETRO_DEVICE_ID_JOYPAD_R2},
    {PadTarget::L3, "l3", "L3", "", RETRO_DEVICE_ID_JOYPAD_L3},
    {PadTarget::R3, "r3", "R3", "", RETRO_DEVICE_ID_JOYPAD_R3},
    {PadTarget::Select, "select", "Select", "Select", RETRO_DEVICE_ID_JOYPAD_SELECT},
    {PadTarget::Start, "start", "Start", "Start", RETRO_DEVICE_ID_JOYPAD_START},
    {PadTarget::Up, "up", "D-Pad Up", "D-Pad Up", RETRO_DEVICE_ID_JOYPAD_UP},
    {PadTarget::Down, "down", "D-Pad Down", "D-Pad Down", RETRO_DEVICE_ID_JOYPAD_DOWN},
    {PadTarget::Left, "left", "D-Pad Left", "D-Pad Left", RETRO_DEVICE_ID_JOYPAD_LEFT},
    {PadTarget::Right, "right", "D-Pad Right", "D-Pad Right", RETRO_DEVICE_ID_JOYPAD_RIGHT},
    {PadTarget::OpenMenu, "open_menu", "Open Menu", "", 0},  // no pad has it (HasTarget)
};
static_assert(std::size(TARGETS) == NUM_PAD_TARGETS);

const TargetInfo& Info(PadTarget target)
{
  return TARGETS[static_cast<std::size_t>(target)];
}

struct SourceInfo
{
  Source source;
  const char* name;
};

// Where the shell puts each button (vr_shell.cpp Controllers()): the Frame has A, B, X, Y and Menu
// on the right, View and the D-Pad on the left; Quest and XR Elite A and B on the right, X, Y and
// Menu on the left.
const std::vector<SourceInfo>& Sources(Profile profile)
{
  static const std::vector<SourceInfo> frame = {
      {{RIGHT, kA}, "A"},
      {{RIGHT, kB}, "B"},
      {{RIGHT, kX}, "X"},
      {{RIGHT, kY}, "Y"},
      {{RIGHT, kMenu}, "Menu"},
      {{LEFT, kView}, "View"},
      {{LEFT, kBumper}, "Left Bumper"},
      {{RIGHT, kBumper}, "Right Bumper"},
      {{LEFT, kTrigger}, "Left Trigger"},
      {{RIGHT, kTrigger}, "Right Trigger"},
      {{LEFT, kGrip}, "Left Grip"},
      {{RIGHT, kGrip}, "Right Grip"},
      {{LEFT, kStick}, "Left Stick click"},
      {{RIGHT, kStick}, "Right Stick click"},
      {{LEFT, kDpadUp}, "D-Pad Up"},
      {{LEFT, kDpadDown}, "D-Pad Down"},
      {{LEFT, kDpadLeft}, "D-Pad Left"},
      {{LEFT, kDpadRight}, "D-Pad Right"},
  };
  static const std::vector<SourceInfo> quest = {
      {{RIGHT, kA}, "A"},
      {{RIGHT, kB}, "B"},
      {{LEFT, kX}, "X"},
      {{LEFT, kY}, "Y"},
      {{LEFT, kMenu}, "Menu"},
      {{LEFT, kTrigger}, "Left Trigger"},
      {{RIGHT, kTrigger}, "Right Trigger"},
      {{LEFT, kGrip}, "Left Grip"},
      {{RIGHT, kGrip}, "Right Grip"},
      {{LEFT, kStick}, "Left Stick click"},
      {{RIGHT, kStick}, "Right Stick click"},
  };
  // A gamepad: the Frame's but the grips, and its own (SDL_GamepadButton's others).
  static const std::vector<SourceInfo> gamepad = [] {
    std::vector<SourceInfo> out;
    std::ranges::copy_if(frame, std::back_inserter(out),
                         [](const SourceInfo& info) { return info.source.control != kGrip; });
    const SourceInfo others[] = {
        {{RIGHT, kGuide}, "Guide"},      {{RIGHT, kMisc}, "Misc"},        {{RIGHT, kTouchpad}, "Touchpad"},
        {{RIGHT, kPaddle1}, "Paddle 1"}, {{RIGHT, kPaddle2}, "Paddle 2"}, {{RIGHT, kPaddle3}, "Paddle 3"},
        {{RIGHT, kPaddle4}, "Paddle 4"}};
    out.insert(out.end(), std::begin(others), std::end(others));
    return out;
  }();
  return profile == Profile::Frame ? frame : profile == Profile::Quest ? quest : gamepad;
}

// The headset's; the gamepads' are gamepad_store.h's.
constexpr Profile PROFILES[] = {Profile::Frame, Profile::Quest};
constexpr PadFamily FAMILIES[] = {PadFamily::DualShock, PadFamily::Psp};

std::string_view Trim(std::string_view s)
{
  while (!s.empty() && s.front() == ' ')
    s.remove_prefix(1);
  while (!s.empty() && s.back() == ' ')
    s.remove_suffix(1);
  return s;
}
}  // namespace

PadFamily FamilyOf(Console console)
{
  return console == Console::PSP ? PadFamily::Psp : PadFamily::DualShock;
}

bool HasTarget(PadFamily family, PadTarget target)
{
  if (target == PadTarget::None || target == PadTarget::Count || target == PadTarget::OpenMenu)
    return false;
  return family == PadFamily::DualShock || Info(target).psp_name[0] != '\0';
}

const std::vector<PadTarget>& GetTargets(PadFamily family)
{
  static const auto make = [](PadFamily f) {
    std::vector<PadTarget> out;
    for (const TargetInfo& info : TARGETS)
    {
      if (HasTarget(f, info.target))
        out.push_back(info.target);
    }
    return out;
  };
  static const std::vector<PadTarget> dualshock = make(PadFamily::DualShock);
  static const std::vector<PadTarget> psp = make(PadFamily::Psp);
  return family == PadFamily::Psp ? psp : dualshock;
}

const char* GetTargetName(PadFamily family, PadTarget target)
{
  if (!HasTarget(family, target))
    return "";
  return family == PadFamily::Psp ? Info(target).psp_name : Info(target).name;
}

unsigned GetJoypadId(PadTarget target)
{
  return Info(target).joypad;
}

std::string GetSourceName(Profile profile, Source source)
{
  for (const SourceInfo& info : Sources(profile))
  {
    if (info.source.control == source.control &&
        (IsOneOf(source.control) || info.source.hand == source.hand))
    {
      return info.name;
    }
  }
  return {};
}

std::optional<Source> FindSource(Profile profile, const std::string& name)
{
  for (const SourceInfo& info : Sources(profile))
  {
    if (name == info.name)
      return info.source;
  }
  return std::nullopt;
}

const std::vector<Source>& GetListenable(Profile profile)
{
  static const auto make = [](Profile p) {
    std::vector<Source> out;
    for (const SourceInfo& info : Sources(p))
    {
      const Control c = info.source.control;
      const Control modifier = HasFrameButtons(p) ? kView : kMenu;
      if (c != kGrip && c != modifier)
        out.push_back(info.source);
    }
    return out;
  };
  static const std::vector<Source> frame = make(Profile::Frame);
  static const std::vector<Source> quest = make(Profile::Quest);
  static const std::vector<Source> gamepad = make(Profile::Gamepad);
  return profile == Profile::Frame ? frame : profile == Profile::Quest ? quest : gamepad;
}

Bindings DefaultBindings(Profile profile, PadFamily family)
{
  using enum PadTarget;
  Bindings b;
  const bool frame = HasFrameButtons(profile);
  const bool psp = family == PadFamily::Psp;
  b[Cross] = {{RIGHT, kA}};
  b[Circle] = {{RIGHT, kB}};
  b[Square] = {{frame ? RIGHT : LEFT, kX}};
  b[Triangle] = {{frame ? RIGHT : LEFT, kY}};
  // L1 and R1: the Frame's bumpers, Quest's triggers (the PSP's L and R too).
  b[L1] = {{LEFT, frame ? kBumper : kTrigger}};
  b[R1] = {{RIGHT, frame ? kBumper : kTrigger}};
  if (!psp)
  {
    b[L2] = {{LEFT, frame ? kTrigger : kGrip}};
    b[R2] = {{RIGHT, frame ? kTrigger : kGrip}};
    b[L3] = {{LEFT, kStick}};
    b[R3] = {{RIGHT, kStick}};
  }
  if (frame)
  {
    b[Select] = {{LEFT, kView}};
    b[Start] = {{RIGHT, kMenu}};
    b[Up] = {{LEFT, kDpadUp}};
    b[Down] = {{LEFT, kDpadDown}};
    b[Left] = {{LEFT, kDpadLeft}};
    b[Right] = {{LEFT, kDpadRight}};
  }
  else
  {
    b[Start] = {{LEFT, kMenu}};
    // The PSP has no R3: its Select is the right stick's click.
    if (psp)
      b[Select] = {{RIGHT, kStick}};
  }
  return b;
}

std::string DescribeBinding(Profile profile, PadFamily family, PadTarget target,
                            const std::vector<Source>& sources)
{
  std::vector<std::string> names;
  for (const Source& source : sources)
  {
    std::string name = GetSourceName(profile, source);
    if (!name.empty())
      names.push_back(std::move(name));
  }
  if (profile == Profile::Quest && target == PadTarget::Select)
    names.emplace_back("Menu then A");
  if (names.empty() && profile == Profile::Quest &&
      (target == PadTarget::Up || target == PadTarget::Down || target == PadTarget::Left ||
       target == PadTarget::Right))
  {
    names.emplace_back(family == PadFamily::Psp ? "Right Stick" : "Left Stick (D-Pad mode)");
  }
  if (names.empty())
    return "None";
  std::string text;
  for (const std::string& name : names)
  {
    if (!text.empty())
      text += " or ";
    text += name;
  }
  return text;
}

std::string FormatBindings(Profile profile, PadFamily family, const Bindings& bindings)
{
  std::string text;
  for (const PadTarget target : GetTargets(family))
  {
    if (!text.empty())
      text += ';';
    text += Info(target).token;
    text += '=';
    bool first = true;
    for (const Source& source : bindings[target])
    {
      const std::string name = GetSourceName(profile, source);
      if (name.empty())
        continue;
      if (!first)
        text += '|';
      text += name;
      first = false;
    }
  }
  return text;
}

Bindings ParseBindings(Profile profile, PadFamily family, const std::string& text)
{
  Bindings out = DefaultBindings(profile, family);
  std::string_view rest = text;
  while (!rest.empty())
  {
    const std::size_t end = std::min(rest.find(';'), rest.size());
    const std::string_view entry = rest.substr(0, end);
    rest.remove_prefix(std::min(end + 1, rest.size()));
    const std::size_t eq = entry.find('=');
    if (eq == std::string_view::npos)
      continue;
    const std::string_view token = Trim(entry.substr(0, eq));
    const auto info = std::ranges::find_if(TARGETS, [&](const TargetInfo& i) { return token == i.token; });
    if (info == std::end(TARGETS) || !HasTarget(family, info->target))
      continue;
    std::vector<Source>& on = out[info->target];
    on.clear();
    std::string_view names = entry.substr(eq + 1);
    while (!names.empty())
    {
      const std::size_t bar = std::min(names.find('|'), names.size());
      const std::string name(Trim(names.substr(0, bar)));
      names.remove_prefix(std::min(bar + 1, names.size()));
      if (const std::optional<Source> source = FindSource(profile, name))
      {
        if (std::ranges::find(on, *source) == on.end())
          on.push_back(*source);
      }
    }
  }
  return out;
}

std::string GetBindingsKey(Profile profile, PadFamily family)
{
  return std::string("VR/controls_") + (profile == Profile::Frame ? "frame" : "quest") +
         (family == PadFamily::Psp ? "_psp" : "_dualshock");
}

std::string GetGameBindingsKey(Profile profile, PadFamily family, const std::string& game)
{
  // The same as UI::PerGameKey (menu_settings.cpp); menu_controller_test checks it.
  return "Game/" + game + "/" + GetBindingsKey(profile, family);
}

StoredBindings ReadBindings(const SettingsStore& store, Profile profile, PadFamily family,
                            const std::string& game)
{
  StoredBindings out;
  SettingValue value;
  if (!game.empty() && store.Get(GetGameBindingsKey(profile, family, game), &value) &&
      std::holds_alternative<std::string>(value))
  {
    out.bindings = ParseBindings(profile, family, std::get<std::string>(value));
    out.own = true;
    return out;
  }
  if (store.Get(GetBindingsKey(profile, family), &value) &&
      std::holds_alternative<std::string>(value))
  {
    out.bindings = ParseBindings(profile, family, std::get<std::string>(value));
    return out;
  }
  out.bindings = DefaultBindings(profile, family);
  return out;
}

void WriteBindings(SettingsStore& store, Profile profile, PadFamily family, const Bindings& bindings,
                   bool own, const std::string& game)
{
  if (own && game.empty())
    return;
  const std::string key =
      own ? GetGameBindingsKey(profile, family, game) : GetBindingsKey(profile, family);
  store.Set(key, FormatBindings(profile, family, bindings));
}

void ResetBindings(SettingsStore& store, Profile profile, PadFamily family, bool own,
                   const std::string& game)
{
  if (own)
  {
    if (!game.empty())
      WriteBindings(store, profile, family, DefaultBindings(profile, family), true, game);
    return;
  }
  store.Erase(GetBindingsKey(profile, family));
}

void SetOwnBindings(SettingsStore& store, bool own, const std::string& game)
{
  if (game.empty())
    return;
  for (const Profile profile : PROFILES)
  {
    for (const PadFamily family : FAMILIES)
    {
      const std::string key = GetGameBindingsKey(profile, family, game);
      SettingValue value;
      const bool has = store.Get(key, &value);
      if (own && !has)
      {
        const Bindings global = ReadBindings(store, profile, family, {}).bindings;
        store.Set(key, FormatBindings(profile, family, global));
      }
      else if (!own && has)
      {
        store.Erase(key);
      }
    }
  }
  SetOwnGamepadBindings(store, own, game);
}

bool HasOwnBindings(const SettingsStore& store, const std::string& game)
{
  if (game.empty())
    return false;
  SettingValue value;
  for (const Profile profile : PROFILES)
  {
    for (const PadFamily family : FAMILIES)
    {
      if (store.Get(GetGameBindingsKey(profile, family, game), &value))
        return true;
    }
  }
  return HasOwnGamepadBindings(store, game);
}
}  // namespace PSXR::VR::Input
