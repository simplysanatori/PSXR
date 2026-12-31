// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/input/gamepad_store.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <iterator>

#include "vr/settings_store.h"

namespace PSXR::VR::Input
{
namespace
{
constexpr const char* KINDS = "VR/controls_pads";
constexpr PadFamily FAMILIES[] = {PadFamily::DualShock, PadFamily::Psp};

std::string Key(const std::string& key, const char* what)
{
  return "VR/controls_pad_" + key + "_" + what;
}

std::string TableKey(const std::string& key, PadFamily family)
{
  return Key(key, family == PadFamily::Psp ? "psp" : "dualshock");
}

std::string OpenMenuKey(const std::string& key)
{
  return Key(key, "open_menu");
}

std::optional<std::string> Text(const SettingsStore& store, const std::string& key)
{
  SettingValue value;
  if (!store.Get(key, &value) || !std::holds_alternative<std::string>(value))
    return std::nullopt;
  return std::get<std::string>(value);
}

std::vector<std::string> Split(const std::string& text)
{
  std::vector<std::string> out;
  for (std::size_t at = 0; at < text.size();)
  {
    const std::size_t end = std::min(text.find('|', at), text.size());
    if (end > at)
      out.push_back(text.substr(at, end - at));
    at = end + 1;
  }
  return out;
}

std::vector<std::string> Kinds(const SettingsStore& store)
{
  return Split(Text(store, KINDS).value_or(""));
}

void AddKind(SettingsStore& store, const std::string& key)
{
  const std::vector<std::string> kinds = Kinds(store);
  if (std::ranges::find(kinds, key) == kinds.end())
    store.Set(KINDS, kinds.empty() ? key : *Text(store, KINDS) + "|" + key);
}

std::string FormatOpenMenu(const std::vector<Source>& sources)
{
  std::string text;
  for (const Source& source : sources)
    text += (text.empty() ? "" : "|") + GetSourceName(Profile::Gamepad, source);
  return text.empty() ? "None" : text;
}

std::vector<Source> ParseOpenMenu(const std::string& text)
{
  std::vector<Source> out;
  for (const std::string& name : Split(text))
  {
    if (const std::optional<Source> source = FindSource(Profile::Gamepad, name))
      out.push_back(*source);
  }
  return out;
}

// SDL_GamepadType (SDL 3).
enum class Kind
{
  Other,
  Xbox,
  DualShock,
  DualSense,
  Nintendo,
  Steam,
};

Kind KindOf(const GamepadState& pad)
{
  if (IsValveGamepad(pad.vendor, pad.product))
    return Kind::Steam;
  switch (pad.type)
  {
  case 2:  // Xbox 360
  case 3:  // Xbox One
    return Kind::Xbox;
  case 4:  // PS3
  case 5:  // PS4
    return Kind::DualShock;
  case 6:  // PS5
    return Kind::DualSense;
  case 7:  // Switch Pro
  case 8:  // Joy-Cons
  case 9:
  case 10:
    return Kind::Nintendo;
  default:
    return pad.nintendo ? Kind::Nintendo : Kind::Other;
  }
}
}  // namespace

std::string GamepadKey(const GamepadState& pad)
{
  if (pad.vendor != 0 || pad.product != 0)
  {
    char key[16];
    std::snprintf(key, sizeof key, "%04x%04x", pad.vendor, pad.product);
    return key;
  }
  std::string key;
  for (const char c : pad.name)
    key += std::isalnum(static_cast<unsigned char>(c)) ? static_cast<char>(std::tolower(static_cast<unsigned char>(c))) : '-';
  return key.empty() ? "gamepad" : key;
}

// Azahar VR's names (frame_xr/input/gamepads.cpp PadTypeName).
std::string GetGamepadName(const GamepadState& pad)
{
  if (IsValveGamepad(pad.vendor, pad.product))
    return pad.name.empty() ? "Steam Controller" : pad.name;  // or a Steam Deck
  switch (pad.type)
  {
  case 2:
    return "Xbox 360";
  case 3:
    return "Xbox One";
  case 4:
    return "DualShock 3";
  case 5:
    return "DualShock 4";
  case 6:
    return "DualSense";
  case 7:
    return "Switch Pro";
  case 8:
    return "Joy-Con (L)";
  case 9:
    return "Joy-Con (R)";
  case 10:
    return "Joy-Con";
  default:
    return pad.name.empty() ? "Gamepad" : pad.name;
  }
}

std::vector<PadTarget> GetGamepadTargets(PadFamily family)
{
  std::vector<PadTarget> out = GetTargets(family);
  out.push_back(PadTarget::OpenMenu);
  return out;
}

// Azahar VR's names (vr_shared edit_devices.cpp SourceName, input/gamepads.cpp PadInputName).
std::string GetGamepadSourceName(const GamepadState& pad, Source source)
{
  const Kind kind = KindOf(pad);
  const bool ps = kind == Kind::DualShock || kind == Kind::DualSense;
  const bool nintendo = kind == Kind::Nintendo;
  const bool xbox = kind == Kind::Xbox || kind == Kind::Steam;
  const bool right = source.hand == 1;
  switch (source.control)
  {
  case kA:
    return ps ? "Cross" : nintendo ? "B" : "A";
  case kB:
    return ps ? "Circle" : nintendo ? "A" : "B";
  case kX:
    return ps ? "Square" : nintendo ? "Y" : "X";
  case kY:
    return ps ? "Triangle" : nintendo ? "X" : "Y";
  case kBumper:
    return ps       ? (right ? "R1" : "L1") :
           nintendo ? (right ? "R" : "L") :
           xbox     ? (right ? "RB" : "LB") :
                      (right ? "Right Bumper" : "Left Bumper");
  case kTrigger:
    return ps       ? (right ? "R2" : "L2") :
           nintendo ? (right ? "ZR" : "ZL") :
           xbox     ? (right ? "RT" : "LT") :
                      (right ? "Right Trigger" : "Left Trigger");
  case kStick:
    return ps ? (right ? "R3" : "L3") : (right ? "Right Stick Click" : "Left Stick Click");
  case kMenu:
    return ps ? "Options" : nintendo ? "Plus" : xbox ? "Menu" : "Start";
  case kView:
    return kind == Kind::DualSense ? "Create" : ps ? "Share" : nintendo ? "Minus" : xbox ? "View" : "Back";
  case kGuide:
    return ps ? "PS" : nintendo ? "Home" : kind == Kind::Steam ? "Steam" : "Guide";
  case kMisc:
    return kind == Kind::DualSense ? "Mute" : nintendo ? "Capture" : "Share";
  case kTouchpad:
    return "Touchpad Click";
  case kPaddle1:
    return kind == Kind::Steam ? "R4" : "Paddle 1";
  case kPaddle2:
    return kind == Kind::Steam ? "L4" : "Paddle 2";
  case kPaddle3:
    return kind == Kind::Steam ? "R5" : "Paddle 3";
  case kPaddle4:
    return kind == Kind::Steam ? "L5" : "Paddle 4";
  default:
    return GetSourceName(Profile::Gamepad, source);  // the D-Pad
  }
}

std::string DescribeGamepadBinding(const GamepadState& pad, const std::vector<Source>& sources)
{
  std::string text;
  for (const Source& source : sources)
    text += (text.empty() ? "" : " or ") + GetGamepadSourceName(pad, source);
  return text.empty() ? "None" : text;
}

StoredBindings ReadGamepadBindings(const SettingsStore& store, const std::string& key, PadFamily family,
                                   const std::string& game)
{
  StoredBindings out;
  const auto read = [&](const std::string& name, bool* own) {
    if (!game.empty())
    {
      if (std::optional<std::string> text = Text(store, PerGameKey(name, game)))
      {
        *own = true;
        return text;
      }
    }
    return Text(store, name);
  };
  const std::optional<std::string> table = read(TableKey(key, family), &out.own);
  out.bindings = table ? ParseBindings(Profile::Gamepad, family, *table) : DefaultBindings(Profile::Gamepad, family);
  if (const std::optional<std::string> open = read(OpenMenuKey(key), &out.own))
    out.bindings[PadTarget::OpenMenu] = ParseOpenMenu(*open);
  return out;
}

void WriteGamepadBindings(SettingsStore& store, const std::string& key, PadFamily family,
                          const Bindings& bindings, bool own, const std::string& game)
{
  if (own && game.empty())
    return;
  AddKind(store, key);
  const auto name = [&](const std::string& global) { return own ? PerGameKey(global, game) : global; };
  store.Set(name(TableKey(key, family)), FormatBindings(Profile::Gamepad, family, bindings));
  store.Set(name(OpenMenuKey(key)), FormatOpenMenu(bindings[PadTarget::OpenMenu]));
}

void ResetGamepadBindings(SettingsStore& store, const std::string& key, PadFamily family, bool own,
                          const std::string& game)
{
  if (own)
  {
    WriteGamepadBindings(store, key, family, DefaultBindings(Profile::Gamepad, family), true, game);
    return;
  }
  store.Erase(TableKey(key, family));
  store.Erase(OpenMenuKey(key));
}

bool GetUseGamepad(const SettingsStore& store, const std::string& key)
{
  return store.GetBool(Key(key, "use"), true);
}

void SetUseGamepad(SettingsStore& store, const std::string& key, bool use)
{
  store.Set(Key(key, "use"), use);
}

void SetOwnGamepadBindings(SettingsStore& store, bool own, const std::string& game)
{
  for (const std::string& key : Kinds(store))
  {
    for (const std::string& name :
         {TableKey(key, FAMILIES[0]), TableKey(key, FAMILIES[1]), OpenMenuKey(key)})
    {
      const std::optional<std::string> global = Text(store, name);
      const bool has = Text(store, PerGameKey(name, game)).has_value();
      if (own && !has && global)
        store.Set(PerGameKey(name, game), *global);
      else if (!own && has)
        store.Erase(PerGameKey(name, game));
    }
  }
}

bool HasOwnGamepadBindings(const SettingsStore& store, const std::string& game)
{
  for (const std::string& key : Kinds(store))
  {
    for (const std::string& name :
         {TableKey(key, FAMILIES[0]), TableKey(key, FAMILIES[1]), OpenMenuKey(key)})
    {
      if (Text(store, PerGameKey(name, game)))
        return true;
    }
  }
  return false;
}
}  // namespace PSXR::VR::Input
