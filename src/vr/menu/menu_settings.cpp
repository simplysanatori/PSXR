// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: Boto VR's one settings table (MenuSettings.*, 51cf92b46c) over PSXR's settings store;
// wording from Azahar VR's tab_menu.cpp (sr-fix 4d7449145) where the feature is the same.

#include "vr/menu/menu_settings.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#include "vr/settings_keys.h"

namespace PSXR::VR::UI {
namespace {

std::size_t Index(SettingId id) {
    return static_cast<std::size_t>(id);
}

SettingRow Row(SettingId id, const char* key, MenuSection section, RowKind kind, const char* label,
               const char* tooltip, Stored stored, double default_value, Scope scope) {
    SettingRow row;
    row.id = id;
    row.key = key;
    row.section = section;
    row.kind = kind;
    row.label = label;
    row.tooltip = tooltip;
    row.stored = stored;
    row.default_value = default_value;
    row.scope = scope;
    return row;
}

SettingRow Slider(SettingId id, const char* key, MenuSection section, const char* label,
                  const char* tooltip, double default_value, Scope scope, double minimum,
                  double maximum, double step, const char* unit, int decimals) {
    SettingRow row = Row(id, key, section, RowKind::Slider, label, tooltip, Stored::Double,
                         default_value, scope);
    row.minimum = minimum;
    row.maximum = maximum;
    row.step = step;
    row.unit = unit;
    row.decimals = decimals;
    return row;
}

SettingRow Choice(SettingId id, const char* key, MenuSection section, RowKind kind,
                  const char* label, const char* tooltip, double default_value, Scope scope,
                  std::vector<SettingOption> options) {
    SettingRow row = Row(id, key, section, kind, label, tooltip, Stored::Int, default_value, scope);
    row.options = std::move(options);
    return row;
}

std::vector<SettingRow> MakeRows() {
    using enum SettingId;
    std::vector<SettingRow> rows;

    // ---- Position (Boto VR's Screen rows; Azahar's Screen Curve and Aspect Ratio) ----
    rows.push_back(Slider(Distance, Keys::kScreenDistance, MenuSection::Screen, "Distance",
                          "How far away the screen is.", Keys::kScreenDistanceDefault,
                          Scope::PerGame, 0.5, 6.0, 0.1, " m", 1));
    rows.push_back(Slider(Size, Keys::kScreenHeight, MenuSection::Screen, "Size",
                          "How tall the screen is.", Keys::kScreenHeightDefault, Scope::PerGame,
                          0.3, 4.0, 0.1, " m", 1));
    {
        // Azahar's steps (input/screen_rig.h kCurveStepsDeg), stored in degrees.
        SettingRow curve =
            Slider(ScreenCurve, Keys::kScreenCurve, MenuSection::Screen, "Screen Curve",
                   "Bends the screen so its sides come toward you.", Keys::kScreenCurveDefault,
                   Scope::PerGame, 0, 90, 15, "°", 0);
        curve.stored = Stored::Int;
        for (int degrees : {0, 15, 30, 45, 60, 75, 90}) {
            curve.options.push_back({degrees == 0 ? "Off" : std::to_string(degrees) + "°",
                                     static_cast<double>(degrees), {}});
        }
        rows.push_back(std::move(curve));
    }
    rows.push_back(Choice(AspectRatio, Keys::kAspectRatio, MenuSection::Screen, RowKind::Segmented,
                          "Aspect Ratio",
                          "The screen's aspect ratio, for games or mods that change it.",
                          Keys::kAspectRatioDefault, Scope::PerGame,
                          {{"Automatic", Keys::kAspectAutomatic, {}},
                           {"Standard (4:3)", Keys::kAspectStandard, {}},
                           {"Widescreen (16:9)", Keys::kAspectWide, {}}}));

    // ---- Controls, Buttons (CONTROLS.md; Face Buttons is Azahar's row) ----
    {
        SettingRow face = Choice(
            FaceButtons, Keys::kFaceButtons, MenuSection::Buttons, RowKind::Segmented,
            "Face Buttons",
            "How A, B, X and Y map to the game's buttons. Alternate puts Triangle on the right "
            "controller and Circle on the left.",
            Keys::kFaceByPosition, Scope::PerGame,
            {{"By Position", Keys::kFaceByPosition, {}}, {"Alternate", Keys::kFaceAlternate, {}}});
        face.profiles = Profiles::Quest; // the Frame's four are in one diamond
        rows.push_back(std::move(face));
    }
    {
        SettingRow shoulders =
            Choice(Shoulders, Keys::kShoulders, MenuSection::Buttons, RowKind::Segmented,
                   "Shoulders", "Which buttons the triggers are. The grips are the other two.",
                   Keys::kShouldersL1R1, Scope::PerGame,
                   {{"L1 and R1", Keys::kShouldersL1R1, {}}, {"L2 and R2", Keys::kShouldersL2R2, {}}});
        shoulders.profiles = Profiles::Quest; // the Frame has bumpers and triggers
        shoulders.consoles = Consoles::PS1 | Consoles::PS2;
        rows.push_back(std::move(shoulders));
    }
    rows.push_back(Choice(LeftStick, Keys::kLeftStick, MenuSection::Buttons, RowKind::Segmented,
                          "Left Stick",
                          "Auto makes it the D-Pad while the game's controller is digital.",
                          Keys::kLeftStickAuto, Scope::PerGame,
                          {{"Auto", Keys::kLeftStickAuto, {}},
                           {"Stick", Keys::kLeftStickStick, {}},
                           {"D-Pad", Keys::kLeftStickDPad, {}}}));

    // ---- Settings, General ----
    rows.push_back(Row(MenuPausesGame, Keys::kMenuPausesGame, MenuSection::General,
                       RowKind::Switch, "Menu Pauses Game",
                       "Pauses the game while this menu is open.", Stored::Bool,
                       Keys::kMenuPausesGameDefault ? 1.0 : 0.0, Scope::Global));

    // ---- Settings, Display ----
    rows.push_back(Choice(Display, Keys::kDisplay, MenuSection::Display, RowKind::Segmented,
                          "Display", "How the game is shown.", Keys::kDisplayStereoScreen,
                          Scope::PerGame,
                          {{"Stereo Screen", Keys::kDisplayStereoScreen, {}},
                           {"Immersive", Keys::kDisplayImmersive, {}}}));
    {
        // PSXR vr-stereo (draft wording): the PS2 core's packed stereo, shown per eye.
        SettingRow geometry = Row(Geometry3D, Keys::kGeometry3D, MenuSection::Display,
                                  RowKind::Switch, "Geometry 3D",
                                  "Draws the game once for each eye, so the scene has depth.",
                                  Stored::Bool, Keys::kGeometry3DDefault ? 1.0 : 0.0,
                                  Scope::PerGame);
        geometry.consoles = Consoles::PS2;
        rows.push_back(std::move(geometry));
    }
    rows.push_back(Choice(Background, Keys::kBackground, MenuSection::Display,
                          RowKind::Segmented, "Background", "What shows behind the screen.",
                          Keys::kBackgroundBlack, Scope::Global,
                          {{"Black", Keys::kBackgroundBlack, {}},
                           {"Passthrough", Keys::kBackgroundPassthrough, {}},
                           {"Chroma Key", Keys::kBackgroundChromaKey, {}}}));
    {
        SettingRow key = Choice(KeyColor, Keys::kKeyColor, MenuSection::Display,
                                RowKind::Segmented, "Key Colour",
                                "The colour Virtual Desktop or OBS removes to show your room.",
                                Keys::kKeyColorGreen, Scope::Global,
                                {{"Green", Keys::kKeyColorGreen, {}},
                                 {"Blue", Keys::kKeyColorBlue, {}},
                                 {"Magenta", Keys::kKeyColorMagenta, {}}});
        key.shown_with = Background;
        key.shown_value = Keys::kBackgroundChromaKey;
        rows.push_back(std::move(key));
    }

    // ---- Edit Controls' own row, at the start of its bar (Boto VR's, f0bafa0d4d) ----
    rows.push_back(Row(ShareButtons, Keys::kShareButtons, MenuSection::EditControls,
                       RowKind::Switch, "Share Buttons",
                       "Lets one button press several controls instead of swapping them.",
                       Stored::Bool, Keys::kShareButtonsDefault ? 1.0 : 0.0, Scope::Global));

    return rows;
}

const std::vector<SettingRow>& Rows() {
    static const std::vector<SettingRow> rows = [] {
        std::vector<SettingRow> made = MakeRows();
        // By section, in the order above within one.
        std::stable_sort(made.begin(), made.end(), [](const SettingRow& a, const SettingRow& b) {
            return a.section < b.section;
        });
        return made;
    }();
    return rows;
}

SettingValue ToStored(const SettingRow& row, double value) {
    switch (row.stored) {
    case Stored::Bool:
        return value != 0.0;
    case Stored::Int:
        return static_cast<int64_t>(std::llround(value));
    case Stored::Double:
        break;
    }
    return value;
}

bool ReadNumber(const SettingsStore& store, const std::string& key, double* out) {
    SettingValue v;
    if (!store.Get(key, &v)) {
        return false;
    }
    if (const bool* b = std::get_if<bool>(&v)) {
        *out = *b ? 1.0 : 0.0;
    } else if (const int64_t* i = std::get_if<int64_t>(&v)) {
        *out = static_cast<double>(*i);
    } else if (const double* d = std::get_if<double>(&v)) {
        *out = *d;
    } else {
        return false;
    }
    return true;
}

} // namespace

MenuTab TabOf(MenuSection section) {
    switch (section) {
    case MenuSection::Screen:
        return MenuTab::Position;
    case MenuSection::Buttons:
    case MenuSection::EditControls:
        return MenuTab::Controls;
    case MenuSection::General:
    case MenuSection::Display:
    case MenuSection::Count:
        break;
    }
    return MenuTab::Settings;
}

std::vector<MenuSection> SectionsOf(MenuTab tab) {
    std::vector<MenuSection> out;
    for (int i = 0; i < static_cast<int>(MenuSection::Count); ++i) {
        if (TabOf(static_cast<MenuSection>(i)) == tab) {
            out.push_back(static_cast<MenuSection>(i));
        }
    }
    return out;
}

const char* SectionName(MenuSection section) {
    switch (section) {
    case MenuSection::Screen:
        return "Screen";
    case MenuSection::Buttons:
        return "Buttons";
    case MenuSection::General:
        return "General";
    case MenuSection::Display:
        return "Display";
    case MenuSection::EditControls:
        return "Edit Controls";
    case MenuSection::Count:
        break;
    }
    return "";
}

uint8_t ConsoleBit(Console console) {
    switch (console) {
    case Console::PS1:
        return Consoles::PS1;
    case Console::PS2:
        return Consoles::PS2;
    case Console::PSP:
        return Consoles::PSP;
    case Console::None:
        break;
    }
    return 0;
}

Console ConsoleFromName(const std::string& name) {
    if (name == "PS1") {
        return Console::PS1;
    }
    if (name == "PS2") {
        return Console::PS2;
    }
    if (name == "PSP") {
        return Console::PSP;
    }
    return Console::None;
}

const std::vector<SettingRow>& GetSettingRows() {
    return Rows();
}

const SettingRow& GetSettingRow(SettingId id) {
    for (const SettingRow& row : Rows()) {
        if (row.id == id) {
            return row;
        }
    }
    static const SettingRow none;
    return none;
}

const SettingRow* FindSettingRow(const std::string& key) {
    for (const SettingRow& row : Rows()) {
        if (row.key == key) {
            return &row;
        }
    }
    return nullptr;
}

double SettingState::Get(SettingId id) const {
    if (id == SettingId::None) {
        return 0.0;
    }
    const bool game = scope == Scope::PerGame && has_game;
    return game ? values.game[Index(id)] : values.global[Index(id)];
}

void SettingState::Set(SettingId id, double value) {
    if (id == SettingId::None) {
        return;
    }
    const SettingRow& row = GetSettingRow(id);
    if (scope == Scope::PerGame && has_game && row.scope == Scope::PerGame) {
        values.game[Index(id)] = value;
        values.own.set(Index(id));
    } else {
        values.global[Index(id)] = value;
        if (!values.own.test(Index(id))) {
            values.game[Index(id)] = value;
        }
    }
}

bool IsShown(const SettingRow& row, const SettingState& state) {
    if (state.console != Console::None && (row.consoles & ConsoleBit(state.console)) == 0) {
        return false;
    }
    const uint8_t profile =
        state.profile == Profile::Frame ? Profiles::Frame : Profiles::Quest;
    if ((row.profiles & profile) == 0) {
        return false;
    }
    if (row.shown_with != SettingId::None && state.Get(row.shown_with) != row.shown_value) {
        return false;
    }
    return true;
}

std::vector<const SettingRow*> GetRows(MenuSection section, const SettingState& state) {
    std::vector<const SettingRow*> out;
    for (const SettingRow& row : Rows()) {
        if (row.section == section && IsShown(row, state)) {
            out.push_back(&row);
        }
    }
    return out;
}

Lock GetLock(const SettingRow& row, const SettingState& state) {
    if (row.kind == RowKind::Header) {
        return Lock::None;
    }
    if (state.scope == Scope::PerGame && row.scope == Scope::Global) {
        return Lock::GlobalOnly;
    }
    if (state.scope == Scope::PerGame && !state.has_game) {
        return Lock::NoGame;
    }
    if (row.id == SettingId::ScreenCurve && !state.can_curve) {
        return Lock::CannotCurve;
    }
    return Lock::None;
}

std::string ExplainLock(Lock lock) {
    switch (lock) {
    case Lock::GlobalOnly:
        return "The same for every game: change it under Global.";
    case Lock::NoGame:
        return "Per-Game values need a running game.";
    case Lock::CannotCurve:
        return "This headset's runtime can't curve the screen.";
    case Lock::NoImmersive:
        return "This game has no Immersive yet.";
    case Lock::None:
        break;
    }
    return {};
}

std::vector<SettingOption> GetOptions(const SettingRow& row, const SettingState& state) {
    std::vector<SettingOption> options = row.options;
    if (row.id == SettingId::Background && !state.passthrough_ok) {
        std::erase_if(options, [](const SettingOption& o) {
            return o.value == Keys::kBackgroundPassthrough;
        });
    }
    if (row.id == SettingId::Display && !state.immersive_ok) {
        for (SettingOption& o : options) {
            if (o.value == Keys::kDisplayImmersive) {
                o.tooltip = ExplainLock(Lock::NoImmersive);
            }
        }
    }
    return options;
}

int FindOption(const std::vector<SettingOption>& options, double value) {
    for (std::size_t i = 0; i < options.size(); ++i) {
        if (std::abs(options[i].value - value) < 1e-6) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

float SliderFraction(const SettingRow& row, double value) {
    if (!row.options.empty()) {
        // Stops: the nearest one's place.
        std::size_t best = 0;
        for (std::size_t i = 1; i < row.options.size(); ++i) {
            if (std::abs(row.options[i].value - value) < std::abs(row.options[best].value - value)) {
                best = i;
            }
        }
        return row.options.size() < 2
                   ? 0.0f
                   : static_cast<float>(best) / static_cast<float>(row.options.size() - 1);
    }
    if (row.maximum <= row.minimum) {
        return 0.0f;
    }
    return static_cast<float>(
        std::clamp((value - row.minimum) / (row.maximum - row.minimum), 0.0, 1.0));
}

double SliderValue(const SettingRow& row, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    if (!row.options.empty()) {
        const auto i = static_cast<std::size_t>(
            std::lround(t * static_cast<float>(row.options.size() - 1)));
        return row.options[std::min(i, row.options.size() - 1)].value;
    }
    double v = row.minimum + (row.maximum - row.minimum) * t;
    if (row.step > 0.0) {
        v = row.minimum + std::round((v - row.minimum) / row.step) * row.step;
    }
    return std::clamp(v, row.minimum, row.maximum);
}

std::string FormatValue(const SettingRow& row, double value) {
    const int option = FindOption(row.options, value);
    if (option >= 0) {
        return row.options[static_cast<std::size_t>(option)].label;
    }
    char text[48];
    std::snprintf(text, sizeof(text), "%.*f%s", row.decimals, value, row.unit.c_str());
    return text;
}

int CountOwnValues(MenuSection section, const SettingState& state) {
    int count = 0;
    for (const SettingRow* row : GetRows(section, state)) {
        if (row->scope == Scope::PerGame && state.values.own.test(Index(row->id))) {
            ++count;
        }
    }
    return count;
}

std::string DescribeOwnValues(int count) {
    if (count == 0) {
        return "Nothing on this tab is set for this game.";
    }
    return count == 1 ? "1 setting on this tab is this game's own."
                      : std::to_string(count) + " settings on this tab are this game's own.";
}

std::string PerGameKey(const std::string& key, const std::string& game) {
    return "Game/" + game + "/" + key;
}

void SetDefaults(SettingsStore& store) {
    for (const SettingRow& row : Rows()) {
        store.SetDefault(row.key, ToStored(row, row.default_value));
    }
}

SettingValues ReadSettings(const SettingsStore& store, const std::string& game) {
    SettingValues out;
    for (const SettingRow& row : Rows()) {
        const std::size_t i = Index(row.id);
        double global = row.default_value;
        ReadNumber(store, row.key, &global);
        out.global[i] = global;
        out.game[i] = global;
        double own = 0.0;
        if (!game.empty() && row.scope == Scope::PerGame &&
            ReadNumber(store, PerGameKey(row.key, game), &own)) {
            out.game[i] = own;
            out.own.set(i);
        }
    }
    return out;
}

void WriteSetting(SettingsStore& store, SettingId id, double value, Scope scope,
                  const std::string& game) {
    const SettingRow& row = GetSettingRow(id);
    if (row.id == SettingId::None) {
        return;
    }
    if (scope == Scope::PerGame && row.scope == Scope::PerGame && !game.empty()) {
        store.Set(PerGameKey(row.key, game), ToStored(row, value));
    } else if (scope == Scope::Global) {
        store.Set(row.key, ToStored(row, value));
    }
}

void UseGlobalValues(SettingsStore& store, MenuSection section, const std::string& game) {
    if (game.empty()) {
        return;
    }
    for (const SettingRow& row : Rows()) {
        if (row.section == section && row.scope == Scope::PerGame) {
            store.Erase(PerGameKey(row.key, game));
        }
    }
}

} // namespace PSXR::VR::UI
