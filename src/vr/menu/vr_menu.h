// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR: copied from Boto VR Source/Core/VideoCommon/VR/FrameUI/VrMenu.h (51cf92b46c): PSXR's tabs,
// rows from vr/menu/menu_settings.h, Edit Controls' chips from the host, the pad drawn by the host.

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "vr/menu/games_snapshot.h"
#include "vr/menu/list_scroll.h"
#include "vr/menu/md3.h"
#include "vr/menu/menu_settings.h"
#include "vr/mods/mods_view.h"

// The VR menu: what is on it for a state, and its drawing, in Azahar VR's menu style (its size,
// rail and Material 3 parts). Laying out and drawing are apart so the pointer's thread can find
// what it is on while another draws. No OpenXR here.
namespace PSXR::VR::UI
{
enum class MenuItem
{
  None,
  TabMain,
  TabGames,
  TabPosition,
  TabControls,
  TabMods,
  TabSettings,
  Resume,
  SaveState,
  LoadState,
  Restart,
  Screenshot,
  Home,    // the PSP's Home
  Analog,  // the DualShock's Analog
  Back,
  Slot,
  AutosaveCard,
  AutosaveEntry,
  AutosaveList,
  AutosaveSettings,
  UndoLoad,
  ControlsPage,
  ControlsScope,
  ControlsMore,
  EditControls,
  EditChip,  // the index is in MenuEditView::chips
  EditCancel,
  EditReset,
  EditDone,
  ResetScreen,
  QuickSave,
  QuickLoad,
  FastForward,
  Stop,
  SwitchToFlat,
  // A row's setting: the index is its SettingId.
  Setting,
  Section,
  Scope,
  ScopeMore,
  GameTile,     // the index is in the list
  GameOptions,  // its three dots
  GamesChip,    // the index is a SystemFilter
  GamesSort,
  GamesSearch,  // the button, the field, the chip with the search
  GamesSearchClear,
  GamesAddFolder,
  GamesKey,  // the index is the letter; '\b', '\n': Backspace, Done
  Scrollbar,
  Popup,
  PopupOption,
  Mods,  // the Mods tab's (vr/mods/mods_menu.h): the index is its target
};

// Main's pages.
enum class MenuPage
{
  Main,
  Save,
  Load,
  EditControls,  // on the Controls tab
};

// The Controls tab's pages.
constexpr int CONTROLS_GAME = 0;
constexpr int CONTROLS_BUTTONS = 1;
constexpr int CONTROLS_SHORTCUTS = 2;

constexpr int NUM_SLOTS = 10;

struct MenuAutosave
{
  std::string path;
  std::string picture;  // a PNG, or empty
  std::string ago;      // "3 Minutes Ago"
  std::string time;     // "2026-11-24 10:14"
  std::string clock;    // "10:14"

  bool operator==(const MenuAutosave&) const = default;
};

// A game's save states.
struct MenuSaves
{
  std::array<std::string, NUM_SLOTS> slots;  // when, or empty
  std::vector<MenuAutosave> autosaves;       // newest first
  bool has_quick_save = false;
  bool autosave_on = false;

  bool operator==(const MenuSaves&) const = default;
};

// The Games tab.
struct MenuGames
{
  enum class Popup
  {
    None,
    Sort,
    Options,
    Covers,  // Choose Another Cover's
    Question,
  };
  // Of a tile's menu.
  enum Option
  {
    Play,
    Favourite,
    AnotherCover,
    NoCover,
    OwnImage,
    ResetCover,
    Download,
    NUM_OPTIONS,
  };
  // Of the question.
  enum Answer
  {
    Cancel,
    Start,
  };

  FrameXr::Menu::GamesList list;
  bool has_window = true;  // where the list is
  std::string running;     // its path in the list
  FrameXr::Menu::SystemFilter chip = FrameXr::Menu::SystemFilter::All;
  FrameXr::Menu::GamesSort sort = FrameXr::Menu::GamesSort::RecentlyPlayed;
  std::vector<int> shown;  // of the list, in this order
  std::string search;
  bool typing = false;  // the keyboard is open
  float scroll = 0.0f;
  Popup popup = Popup::None;
  std::string game;  // whose menu or question it is: its path
  bool loses_progress = false;
  float title_scroll = 0.0f;  // of the title pointed at (dp)

  const FrameXr::Menu::GameEntry* Find(int index) const;
  const FrameXr::Menu::GameEntry* FindGame(const std::string& path) const;
  // After the list, the chip or the order changed.
  void UpdateShown();
  // A key of the keyboard. Its tiles are the ones that match.
  void Type(char key);

  bool operator==(const MenuGames&) const = default;
};

// A control of the game's pad on Edit Controls: its chip, where its line ends on the drawing, and
// what presses it (the controls editor and PadArt make these).
struct MenuEditChip
{
  std::string name;     // "Cross"
  std::string binding;  // "A"
  FrameXr::Menu::Rect rect;
  float x = 0.0f;
  float y = 0.0f;
  int target = -1;  // the control (vr/input/bindings.h PadTarget)

  bool operator==(const MenuEditChip& o) const
  {
    return name == o.name && binding == o.binding && rect.x0 == o.rect.x0 && rect.y0 == o.rect.y0 &&
           rect.x1 == o.rect.x1 && rect.y1 == o.rect.y1 && x == o.x && y == o.y &&
           target == o.target;
  }
};

struct MenuEditView
{
  std::vector<MenuEditChip> chips;
  int listening = -1;    // the chip being changed
  std::string prompt;    // "Press a Button"
  std::string pad_name;  // "PS2 controller"

  bool operator==(const MenuEditView&) const = default;
};

struct MenuState
{
  MenuTab tab = MenuTab::Main;
  MenuPage page = MenuPage::Main;
  bool autosave_list = false;
  MenuSaves saves;
  std::string undo_load;  // "Slot 3 Loaded: 10:22"
  int controls_page = CONTROLS_GAME;
  std::string edit_lock;  // why they cannot be changed
  // The mapping in use is this game's own.
  Scope pad_scope = Scope::Global;
  MenuEditView edit;

  std::string title;
  bool analog = false;  // the DualShock's Analog light
  bool fast_forward = false;
  bool can_flat = false;  // a Flat window to switch to

  MenuGames games;
  // The hovered one is where the D-Pad is.
  bool focus = false;

  SettingState settings;
  MenuSection section = MenuSection::General;  // of the Settings tab
  std::array<float, NUM_SECTIONS> scroll{};
  // The row with its drop-down menu open.
  SettingId open_setting = SettingId::None;
  bool open_scope = false;      // the menu of the dots
  bool open_pad_scope = false;  // the same on the Controls tab

  MenuItem hover = MenuItem::None;
  MenuItem pressed = MenuItem::None;
  int hover_index = 0;
  int hover_option = -1;
  bool show_tooltip = false;  // of what is under the pointer
  PSXR::VR::Mods::ModsView mods;  // the Mods tab (vr/mods)

  bool operator==(const MenuState&) const = default;
};

struct MenuWidget
{
  enum class Kind
  {
    Headline,
    Text,
    Rail,
    Tile,
    Button,
    Segmented,
    Switch,
    Slider,
    Back,
    Slot,
    AutosaveCard,
    AutosaveEntry,
    Popup,
    Snackbar,
    Pad,
    IconButton,
    Header,
    Dropdown,
    Menu,    // an open drop-down menu
    Option,  // of it; drawn with it
    Scrollbar,
    More,  // three dots
    EditPad,
    Chip,
    Choice,  // one of a row of chips: the chosen one is filled
    Guide,   // what to do, in two lines
    GameTile,
    GameOptions,  // drawn with its tile
    GamesChip,
    GamesCount,
    RoundButton,
    SearchField,
    SearchChip,
    NoMatches,
    Key,
    Question,
    Action,  // a row that does something
    Mods,    // the Mods tab (vr/mods/mods_menu.h): the whole tab, or one of its hits
  };

  Kind kind = Kind::Text;
  MenuItem item = MenuItem::None;
  int index = 0;
  FrameXr::Menu::Rect rect;     // what the pointer hits
  FrameXr::Menu::Rect control;  // the control within a row
  std::string label;
  std::string value;
  char32_t icon = 0;
  bool active = false;
  bool disabled = false;
  bool danger = false;
  float t = 0.0f;
  int selected = -1;
  std::vector<std::string> options;
  std::string note;     // under the label
  std::string tooltip;  // what it does, or why it cannot be changed
  // In a list: nothing of it is past this.
  bool clipped = false;
  FrameXr::Menu::Rect clip;
};

// The list of a page that scrolls.
struct MenuList
{
  FrameXr::Menu::Scrolling::Bar bar;
  MenuSection section = MenuSection::General;
  float row_h = 0.0f;
  bool games = false;  // the Games tab's
  bool files = false;  // (Boto's page of folders; not in PSXR yet)
};

float& GetScroll(MenuState* state, const MenuList& list);
float GetScroll(const MenuState& state, const MenuList& list);

// Whether the game goes on behind the menu: a page whose settings show on it.
bool ShowsGame(MenuTab tab, MenuSection section);

// A menu picture: RGBA.
struct MenuPicture
{
  int width = 0;
  int height = 0;
  std::vector<uint8_t> pixels;
};

class VrMenu
{
public:
  // A picture's pixels, or null.
  using GetPicture = std::function<const MenuPicture*(const std::string& path)>;

  // dp; 1 dp is 1.25 mm at 1.2 m, as Azahar's.
  static constexpr float WIDTH = 840.0f;
  static constexpr float HEIGHT = 560.0f;
  static constexpr float METRES_PER_DP = 0.00125f;

  static std::vector<MenuWidget> Layout(const MenuState& state);
  // Edit Controls: where the drawing and the chips go (the host lays out MenuEditView::chips).
  static FrameXr::Menu::Rect GetEditArea();
  // The nearest one from a point in a direction (dx, dy): -1, 0 or 1.
  static const MenuWidget* Next(const std::vector<MenuWidget>& widgets, float x, float y, int dx,
                                int dy);
  // With the D-Pad, off the grid: what can be gone to.
  static bool CanFocus(const MenuWidget& widget, bool popup);
  // The page's list, if it has one (its bar is not valid when everything fits).
  static std::optional<MenuList> GetList(const MenuState& state);

  // The widget at a point that does something, or null. `greyed`: also one that cannot be used now
  // but says why.
  static const MenuWidget* At(const std::vector<MenuWidget>& widgets, float x, float y,
                              bool greyed = false);
  // The option of a segmented button at `x`.
  static int OptionAt(const MenuWidget& widget, float x);
  // 0..1 along a slider at `x`.
  static float SliderAt(const MenuWidget& widget, float x);

  // Covers for the drawing, and what it found out.
  struct GamesDraw
  {
    // A game's composed cover, or null: none, or not yet.
    std::function<const FrameXr::Menu::GameIcon*(const FrameXr::Menu::GameEntry&)> get_cover;
    // Titles that are cut: the game's index, and how much too high it is.
    std::vector<std::pair<int, float>> cut_titles;
  };

  // What the host draws into the menu: the game's pad (PadArt, vr/padart) in `area`, with the line
  // of Edit Controls' chip `lit` (-1: none).
  struct DrawExtras
  {
    std::function<void(FrameXr::Menu::Kit*, FrameXr::Menu::Canvas*, const FrameXr::Menu::Rect& area,
                       const MenuState& state, int lit)>
        draw_pad;
  };

  static void Draw(FrameXr::Menu::Kit* kit, FrameXr::Menu::Canvas* canvas,
                   const MenuState& state, const GetPicture& get_picture,
                   GamesDraw* games = nullptr, const DrawExtras* extras = nullptr);
};
}  // namespace PSXR::VR::UI
