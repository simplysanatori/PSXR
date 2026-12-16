// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shell/vr_shell.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <set>
#include <utility>
#include <vector>

#include "vr/controls/controls_page.h"
#include "vr/input/pad_filter.h"
#include "vr/log.h"
#include "vr/menu/md3.h"
#include "vr/menu/toast_fit.h"
#include "vr/menu/menu_controller.h"
#include "vr/menu/menu_renderer.h"
#include "vr/menu/menu_settings.h"
#include "vr/menu/vr_menu.h"
#include "vr/pointer/beam.h"
#include "vr/pointer/geometry.h"
#include "vr/pointer/panel_grab.h"
#include "vr/qt_mirror/window_panel.h" // PSXR display
#include "vr/settings_keys.h"
#include "vr/shell/disc_id.h"
#include "vr/shell/game_scan.h"
#include "vr/ui/png_write.h"
#ifdef PSXR_HAVE_PADART
#include "vr/padart/pad_art.h"
#endif

namespace PSXR::VR {

namespace {

namespace In = PSXR::VR::Input;
namespace UI = PSXR::VR::UI;
namespace Fx = FrameXr::Input;
using Clock = std::chrono::steady_clock;

constexpr float kPanelDistance = 1.2f; // VrMenu's 1.25 mm a dp is at 1.2 m
constexpr float kPanelWidth = UI::VrMenu::WIDTH * UI::VrMenu::METRES_PER_DP;
constexpr float kPanelHeight = UI::VrMenu::HEIGHT * UI::VrMenu::METRES_PER_DP;
constexpr float kBeamWidth = 0.008f;  // Azahar VR's visuals.cpp
constexpr float kBeamLength = 2.0f;   // a ray that misses the panel
constexpr float kTriggerOn = In::PadFilter::PRESS_ON;
constexpr float kTriggerOff = In::PadFilter::PRESS_OFF;
constexpr float kFlickOn = 0.6f, kFlickOff = 0.3f;
constexpr uint64_t kSweepFrames = 12; // XR frames on a page before its picture is taken

XrPosef ToXr(const Fx::Posef& p) {
    return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w},
            {p.position.x, p.position.y, p.position.z}};
}

Fx::Posef FromXr(const XrPosef& p) {
    return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w},
            {p.position.x, p.position.y, p.position.z}};
}

const char* CommandName(CoreCommand c) {
    switch (c) {
    case CoreCommand::Pause:
        return "pause";
    case CoreCommand::Resume:
        return "resume";
    case CoreCommand::Reset:
        return "reset";
    case CoreCommand::SaveState:
        return "save state";
    case CoreCommand::LoadState:
        return "load state";
    case CoreCommand::Unload:
        return "unload";
    case CoreCommand::Screenshot:
        return "screenshot";
    case CoreCommand::Analog:
        return "analog";
    case CoreCommand::ChangeDisc:
        return "change disc";
    case CoreCommand::FrameAdvance:
        return "frame advance";
    }
    return "?";
}

/// Frame's controllers (valve/frame_controller), else Quest's layout.
UI::Profile ProfileOf(const std::string& path) {
    return path.empty() || path.find("frame_controller") != std::string::npos ? UI::Profile::Frame
                                                                              : UI::Profile::Quest;
}

/// The InputFrame as PadFilter's two hands. Frame: A, B, X, Y and Menu on the right, View and
/// the D-Pad on the left. Quest: X, Y and Menu on the left.
In::ControllerState Controllers(const Fx::InputFrame& f, UI::Profile profile) {
    In::ControllerState cs;
    const auto hand = [](const Fx::HandInput& h, In::HandState& out) {
        out.trigger = h.trigger;
        out.grip = h.grip;
        out.stick_x = h.stick.x;
        out.stick_y = h.stick.y;
        out.buttons |= h.bumper ? In::Bit(In::kBumper) : 0u;
        out.buttons |= h.stick_click ? In::Bit(In::kStick) : 0u;
    };
    hand(f.hand[0], cs.left);
    hand(f.hand[1], cs.right);
    const auto set = [](In::HandState& h, In::Control c, bool on) {
        h.buttons |= on ? In::Bit(c) : 0u;
    };
    In::HandState& xy = profile == UI::Profile::Frame ? cs.right : cs.left;
    set(cs.right, In::kA, f.a);
    set(cs.right, In::kB, f.b);
    set(xy, In::kX, f.x);
    set(xy, In::kY, f.y);
    set(xy, In::kMenu, f.menu);
    set(cs.left, In::kView, f.view);
    set(cs.left, In::kDpadUp, f.dpad_up);
    set(cs.left, In::kDpadDown, f.dpad_down);
    set(cs.left, In::kDpadLeft, f.dpad_left);
    set(cs.left, In::kDpadRight, f.dpad_right);
    return cs;
}

/// A stick pushed past kFlickOn is one step until it is back under kFlickOff.
int Flick(float value, int* held) {
    const int dir = value > kFlickOn ? 1 : value < -kFlickOn ? -1 : 0;
    if (std::abs(value) < kFlickOff) {
        *held = 0;
        return 0;
    }
    if (dir != 0 && dir != *held) {
        *held = dir;
        return dir;
    }
    return 0;
}

/// Azahar VR's HandUsed (vis/visuals.cpp): a button, trigger, grip or stick of this hand in use.
/// The Frame has A, B, X, Y and Menu on the right; Quest has X, Y and Menu on the left.
bool HandUsed(const Fx::InputFrame& in, int h, UI::Profile profile) {
    const Fx::HandInput& hand = in.hand[static_cast<size_t>(h)];
    bool used = hand.trigger > 0.1f || hand.grip > 0.1f || hand.bumper || hand.stick_click ||
                std::abs(hand.stick.x) > 0.2f || std::abs(hand.stick.y) > 0.2f;
    const int xy = profile == UI::Profile::Frame ? 1 : 0;
    if (h == 1) {
        used = used || in.a || in.b;
    } else {
        used = used || in.view || in.dpad_up || in.dpad_down || in.dpad_left || in.dpad_right;
    }
    return used || (h == xy && (in.x || in.y || in.menu));
}

std::string When(const std::filesystem::path& path) {
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(path, ec);
    if (ec) {
        return {};
    }
    const auto sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        t - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
    const std::time_t tt = std::chrono::system_clock::to_time_t(sys);
    std::tm tm{};
    localtime_r(&tt, &tm);
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &tm);
    return text;
}

/// What the D-Pad reaches from the first control, of all it can go to (menu_dump's CheckReach).
std::pair<int, int> PadReach(const std::vector<UI::MenuWidget>& widgets, std::string* missed) {
    const bool popup = std::any_of(widgets.begin(), widgets.end(), [](const UI::MenuWidget& w) {
        return w.item == UI::MenuItem::PopupOption;
    });
    std::vector<const UI::MenuWidget*> all;
    for (const UI::MenuWidget& w : widgets) {
        if (UI::PadFocusable(w, popup)) {
            all.push_back(&w);
        }
    }
    if (all.empty()) {
        return {0, 0};
    }
    std::set<const UI::MenuWidget*> seen{all.front()};
    std::vector<const UI::MenuWidget*> todo{all.front()};
    while (!todo.empty()) {
        const UI::MenuWidget* w = todo.back();
        todo.pop_back();
        for (const auto [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
            const UI::MenuWidget* n = UI::PadStep(widgets, *w, dx, dy);
            if (n && seen.insert(n).second) {
                todo.push_back(n);
            }
        }
    }
    for (const UI::MenuWidget* w : all) {
        if (!seen.count(w)) {
            *missed += (missed->empty() ? "" : ", ") + (w->label.empty() ? w->value : w->label);
        }
    }
    return {static_cast<int>(seen.size()), static_cast<int>(all.size())};
}

struct SweepPage {
    const char* name;
    UI::MenuTab tab;
    UI::MenuPage page;
};

constexpr SweepPage kSweep[] = {
    {"main", UI::MenuTab::Main, UI::MenuPage::Main},
    {"save", UI::MenuTab::Main, UI::MenuPage::Save},
    {"load", UI::MenuTab::Main, UI::MenuPage::Load},
    {"games", UI::MenuTab::Games, UI::MenuPage::Main},
    {"position", UI::MenuTab::Position, UI::MenuPage::Main},
    {"controls", UI::MenuTab::Controls, UI::MenuPage::Main},
    {"settings", UI::MenuTab::Settings, UI::MenuPage::Main},
};

} // namespace

struct VrShell::State {
    VrShell* owner;
    ShellOptions opt;
    // PSXR desktop: the toast (ShowToast), drawn on this thread when it changes.
    std::mutex toast_mutex;
    std::string toast_text; ///< toast_mutex
    bool toast_new = false; ///< toast_mutex
    std::atomic<bool> close_menu{false}; ///< CloseMenu
    int64_t toast_until_ns = 0;
    bool toast_placed = false;
    XrPosef toast_pose{{0, 0, 0, 1}, {0, 0, 0}};
    float toast_width_m = 0.0f, toast_height_m = 0.0f;
    FrameXr::Menu::Canvas toast_canvas;
    std::unique_ptr<FrameXr::Menu::Kit> toast_kit;

    /// The toast's quad (the last of the overlay's), and its picture when it is new.
    void Toast(const FrameInput& in, const Fx::InputFrame& input, FrameOverlay* out) {
        std::string text;
        {
            std::scoped_lock lock{toast_mutex};
            if (toast_new) {
                toast_new = false;
                text = toast_text;
            }
        }
        if (!text.empty()) {
            // The kit's text at the menu's density; the box as wide as the text (toast_fit.h).
            constexpr float kDp = 2.0f;
            if (!toast_kit) {
                toast_kit = std::make_unique<FrameXr::Menu::Kit>(kDp);
            }
            const float text_dp = toast_kit->TextWidth(FrameXr::Menu::Type::Title, text);
            const float pad_dp = 24.0f;
            const float w_dp = std::max(160.0f, text_dp + 2.0f * pad_dp);
            const float h_dp = 48.0f;
            toast_canvas.Init(static_cast<int>(std::lround(w_dp * kDp)), static_cast<int>(std::lround(h_dp * kDp)));
            toast_canvas.Clear({0.0f, 0.0f, 0.0f, 0.0f});
            toast_kit->Begin(toast_canvas);
            toast_kit->Fill({0.0f, 0.0f, w_dp, h_dp}, h_dp * 0.5f, 0x2B2930, 0.94f);
            toast_kit->TextMid(w_dp * 0.5f, h_dp * 0.5f, FrameXr::Menu::Type::Title, 0xE6E0E9, text, 1);
            out->upload[static_cast<int>(OverlayImage::Toast)] = {
                toast_canvas.px.data(), static_cast<uint32_t>(toast_canvas.w),
                static_cast<uint32_t>(toast_canvas.h), true};
            toast_width_m = w_dp * UI::VrMenu::METRES_PER_DP;
            toast_height_m = h_dp * UI::VrMenu::METRES_PER_DP;
            toast_until_ns = in.now_ns + FrameXr::ToastFit::kShortNs;
            toast_placed = false;
        }
        if (toast_until_ns == 0 || in.now_ns > toast_until_ns) {
            return;
        }
        if (!toast_placed) {
            // In front of the head and a little below where it looks, facing it.
            Fx::Vec3f head{0.0f, 0.0f, 0.0f};
            Fx::Vec3f ahead{0.0f, 0.0f, -1.0f};
            if (in.have_input && input.head_active) {
                head = input.head.position;
                const Fx::Vec3f f = Fx::Rotate(input.head.orientation, {0.0f, 0.0f, -1.0f});
                if (std::hypot(f.x, f.z) > 0.1f) {
                    ahead = Fx::Normalized(Fx::Vec3f{f.x, 0.0f, f.z});
                }
            }
            const Fx::Vec3f at = head + ahead * 1.0f + Fx::Vec3f{0.0f, -0.25f, 0.0f};
            toast_pose = ToXr({Fx::FaceViewer(at, head, {0.0f, 1.0f, 0.0f}), at});
            toast_placed = true;
        }
        OverlayQuad& q = out->quads[kQuadToast];
        q.visible = true;
        q.image = OverlayImage::Toast;
        q.pose = toast_pose;
        q.width_m = toast_width_m;
        q.height_m = toast_height_m;
    }
    In::PadFilter filter;
    UI::MenuController menu;
    // controls-qt: Edit Controls and the bindings PadFilter reads.
    Controls::ControlsPage controls;
    std::atomic<bool> store_changed{false}; ///< from any thread (the Qt pages)
    int store_subscription = 0;
    int64_t last_ns = 0;
    uint32_t logged_joypad = 0; ///< PSXR_PAD_LOG
    UI::VrMenu::DrawExtras extras;
    std::vector<uint32_t> beam_art;
    bool beam_sent = false;

    CoreControl* core = nullptr;
    ShellGame game;
    UI::Profile profile = UI::Profile::Frame;
    std::string profile_path;
    bool passthrough_ok = false; // PSXR android: the session's FrameInput
    std::string console;
    bool had_input = false;

    bool open = false;
    bool paused_by_menu = false;
    bool drawn = false;           ///< drawn_state posted since the menu opened
    UI::MenuState drawn_state;    ///< the state posted last
    uint64_t posted_seq = 0;      ///< its number (MenuRenderer::Post)
    uint64_t open_seq = 0;        ///< the first one posted since the menu opened
    bool fresh = false;           ///< the next upload is the first since the menu opened
    XrPosef panel{{0, 0, 0, 1}, {0, 0, -kPanelDistance}};

    // While open: what was down the frame before, so a press is a press made in the menu.
    Fx::InputFrame prev;
    bool a_armed = false, b_armed = false, bumper_armed[2] = {};
    std::array<bool, 2> trigger_armed{}, trigger_down{};
    int pointer_hand = 1;
    bool on_panel = false;
    Fx::PanelGrab grab; ///< a Frame grip moves the menu (Azahar VR's)
    /// When each controller was last used or moved: an idle one's beam fades (Azahar VR's).
    std::array<FrameXr::Vis::HandActivity, 2> activity{};
    int flick_x = 0, flick_y = 0;

    // The Games tab's list (SetGames, any thread).
    std::mutex games_mutex;
    FrameXr::Menu::GamesList games;
    bool games_new = false;
    /// Close Game: the menu opens on the Games tab once the core is gone (SetCore(null)).
    bool user_stop = false, playing_next = false, open_games = false;
    bool recentre = false; ///< Reset Position, sent with this frame's overlay
    /// A Display value changed somewhere (the menu, the Qt pages, the command line): checked on
    /// the XR thread for an Immersive no core has.
    std::atomic<bool> display_check{true};
    int display_subscription = 0;

    UI::MenuGames::Popup logged_popup = UI::MenuGames::Popup::None;
    std::string logged_page; ///< PSXR_MENU_PLACES: the page whose places were logged last
    int sweep_step = -1; ///< -1: not begun; past the pages: done
    uint64_t sweep_next = 0;
    uint64_t draws_logged = 0;

    /// The menu's drawing thread (last: it goes first, before what its drawing reads).
    std::unique_ptr<UI::MenuRenderer> renderer;

    State(VrShell* owner_, ShellOptions o)
        : owner{owner_}, opt{std::move(o)}, menu{*opt.settings}, controls{*opt.settings} {
        // Static, and it reads only the state it is handed: safe on the drawing thread.
        extras.draw_pad = Controls::ControlsPage::DrawPad;
        // A change from the Qt pages (or the menu itself) is read on the next XR frame.
        store_subscription = opt.settings->Subscribe(
            {}, [this](const std::string&, const SettingValue&) { store_changed = true; });
        // On the drawing thread: nothing it reads changes after this.
        renderer = std::make_unique<UI::MenuRenderer>(
            opt.px_per_dp, static_cast<int>(std::lround(UI::VrMenu::WIDTH * opt.px_per_dp)),
            static_cast<int>(std::lround(UI::VrMenu::HEIGHT * opt.px_per_dp)),
            [this](FrameXr::Menu::Kit* kit, FrameXr::Menu::Canvas* canvas,
                   const UI::MenuState& state) {
                UI::VrMenu::Draw(kit, canvas, state,
                                 [](const std::string&) { return nullptr; }, nullptr, &extras);
            });
        const std::vector<uint8_t> art = FrameXr::Vis::BeamArt();
        beam_art.resize(art.size() / 4);
        std::memcpy(beam_art.data(), art.data(), beam_art.size() * 4);
        display_subscription = opt.settings->Subscribe(
            "", [this](const std::string& key, const SettingValue&) {
                const std::string tail = std::string("/") + Keys::kImmersiveMode;
                if (key == Keys::kImmersiveMode ||
                    (key.size() > tail.size() &&
                     key.compare(key.size() - tail.size(), tail.size(), tail) == 0)) {
                    display_check = true;
                }
            });
    }

    ~State() {
        opt.settings->Unsubscribe(display_subscription);
        opt.settings->Unsubscribe(store_subscription);
    }

    /// No core has Immersive yet: a Display of Immersive (global or this game's) goes back to
    /// Stereo Screen, and the menu shows it so (the option's tooltip says why).
    void RefuseImmersive() {
        // PSXR host3d: a core with an Immersive mode keeps the choice; it starts once the core
        // says the game has it (vr/stereo/stereo_screen.h). Refused only for a core without one.
        // No core yet: kept until one says.
        if (!owner->three_d_caps) {
            return;
        }
        const ThreeDCaps caps = owner->three_d_caps();
        if (!caps.known || caps.immersive || caps.immersive_ok) {
            return;
        }
        SettingsStore& store = *opt.settings;
        bool refused = false;
        const auto check = [&](const std::string& key) {
            if (store.GetBool(key, false)) {
                store.Set(key, false);
                refused = true;
            }
        };
        check(Keys::kImmersiveMode);
        if (!game.key.empty()) {
            check(PerGameKey(Keys::kImmersiveMode, game.key));
        }
        if (refused) {
            VR_LOG_INFO("shell: Immersive Mode refused, back to Off (%s)",
                        UI::ExplainLock(UI::Lock::NoImmersive).c_str());
            if (open) {
                menu.Refresh();
            }
        }
    }

    FrameXr::Menu::GamesList CurrentGames() {
        std::scoped_lock lock{games_mutex};
        return games;
    }

    void Screenshot() {
        if (!core || game.key.empty()) {
            VR_LOG_WARNING("shell: screenshot: no game runs");
            return;
        }
        const std::time_t now = std::time(nullptr);
        std::tm tm{};
        localtime_r(&now, &tm);
        char stamp[32];
        std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
        const std::string dir = opt.screenshots_dir.empty() ? game.states_dir + "/../screenshots"
                                                            : opt.screenshots_dir;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        std::string path = dir + "/" + game.key + "-" + stamp + ".png";
        for (int i = 2; std::filesystem::exists(path) && i < 100; i++) {
            path = dir + "/" + game.key + "-" + stamp + "-" + std::to_string(i) + ".png";
        }
        Request(CoreCommand::Screenshot, path);
    }

    void Analog() {
        const UI::Console console = GameConsole();
        if (console != UI::Console::PS1 && console != UI::Console::PS2) {
            VR_LOG_WARNING("shell: analog: no PS1 or PS2 game runs");
            return;
        }
        // libretro_frontend.h: PSXR_DEVICE_ID_JOYPAD_ANALOG, which no core reads yet.
        Request(CoreCommand::Analog);
    }

    void ToggleFastForward() {
        if (!core) {
            VR_LOG_WARNING("shell: fast forward: no game runs");
            return;
        }
        core->SetFastForward(!core->FastForward());
        VR_LOG_INFO("shell: fast forward %s", core->FastForward() ? "on" : "off");
        menu.MutableState().fast_forward = core->FastForward();
    }

    /// Close Game (and View held 1.5 s): the core unloads; the menu opens on the Games tab.
    void Stop() {
        if (!core) {
            VR_LOG_WARNING("shell: close game: no game runs");
            return;
        }
        user_stop = true;
        Request(CoreCommand::Unload);
    }

    void Play(const std::string& path) {
        const FrameXr::Menu::GamesList list = CurrentGames();
        const FrameXr::Menu::GameEntry* entry = nullptr;
        if (list) {
            for (const FrameXr::Menu::GameEntry& g : list->games) {
                if (g.path == path) {
                    entry = &g;
                }
            }
        }
        if (!entry || !opt.play) {
            VR_LOG_WARNING("shell: play %s: %s", path.c_str(),
                           entry ? "the host starts no games" : "not in the list");
            return;
        }
        if (!std::filesystem::exists(path)) {
            VR_LOG_WARNING("shell: play %s: the file isn't there", path.c_str());
            return;
        }
        const char* console = FrameXr::Menu::SystemName(entry->system);
        VR_LOG_INFO("shell: play %s (%s)", path.c_str(), console);
        playing_next = true;
        Close();
        opt.play(path, console);
        if (core) {
            Request(CoreCommand::Unload);
        }
    }

    /// View then L3 / Menu then B.
    void StereoToggle() {
        // The host's StereoScreen (SetStereoToggle); OnFrame holds core_mutex, which guards it.
        if (owner->stereo_toggle) {
            owner->stereo_toggle();
        } else {
            VR_LOG_INFO("shell: Immersive Mode: nothing to switch yet");
        }
    }


    UI::Console GameConsole() const {
        return core ? UI::ConsoleFromName(core->Console()) : UI::Console::None;
    }

    In::PadConfig PadConfigFor() const {
        const UI::SettingValues v = UI::ReadSettings(*opt.settings, game.key);
        const auto value = [&](UI::SettingId id) {
            return static_cast<int>(std::lround(v.game[static_cast<size_t>(id)]));
        };
        In::PadConfig c;
        c.profile = profile == UI::Profile::Frame ? In::Profile::Frame : In::Profile::Quest;
        const UI::Console console = GameConsole();
        c.console = console == UI::Console::PS1   ? In::Console::PS1
                    : console == UI::Console::PSP ? In::Console::PSP
                                                  : In::Console::PS2;
        c.face_buttons = value(UI::SettingId::FaceButtons) == Keys::kFaceAlternate
                             ? In::FaceButtons::Alternate
                             : In::FaceButtons::ByPosition;
        c.shoulders = value(UI::SettingId::Shoulders) == Keys::kShouldersL2R2
                          ? In::Shoulders::TriggersAsL2R2
                          : In::Shoulders::TriggersAsL1R1;
        const int stick = value(UI::SettingId::LeftStick);
        c.left_stick = stick == Keys::kLeftStickStick  ? In::LeftStickMode::Stick
                       : stick == Keys::kLeftStickDPad ? In::LeftStickMode::DPad
                                                       : In::LeftStickMode::Auto;
        c.bindings = Controls::CurrentBindings(*opt.settings, profile, console, game.key);
        return c;
    }

    std::string StatePath(const std::string& what) const {
        return game.states_dir + "/" + game.key + "." + what + ".state";
    }

    void FillSaves() {
        UI::MenuSaves& saves = menu.MutableState().saves;
        saves.has_quick_save = !game.key.empty() && std::filesystem::exists(StatePath("quick"));
        for (int i = 0; i < UI::NUM_SLOTS; i++) {
            saves.slots[static_cast<size_t>(i)] =
                game.key.empty() ? std::string() : When(StatePath("slot" + std::to_string(i + 1)));
        }
    }

    void Request(CoreCommand command, const std::string& path = {}) {
        if (!core) {
            VR_LOG_WARNING("shell: %s: no game runs", CommandName(command));
            return;
        }
        if (!path.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(game.states_dir, ec);
        }
        VR_LOG_INFO("shell: %s%s%s", CommandName(command), path.empty() ? "" : " ", path.c_str());
        VrShell* shell = owner;
        core->Request(command, path, [shell](const CoreCommandResult& r) {
            std::scoped_lock lock{shell->done_mutex};
            shell->done.push_back(r);
        });
    }

    bool PausesGame() const {
        return opt.settings->GetBool(Keys::kMenuPausesGame, Keys::kMenuPausesGameDefault);
    }

    /// Menu Pauses Game: paused while open, and only resumed if the menu paused it.
    void ApplyPause() {
        const bool want = open && PausesGame();
        if (want && !paused_by_menu && core && core->Running() && !core->Paused()) {
            paused_by_menu = true;
            Request(CoreCommand::Pause);
        } else if (!want && paused_by_menu) {
            paused_by_menu = false;
            Request(CoreCommand::Resume);
        }
    }

    void Open(const Fx::InputFrame& in, bool have_input) {
        UI::MenuContext ctx;
        ctx.game = game.key;
        ctx.title = game.title;
        ctx.console = GameConsole();
        ctx.profile = profile;
        ctx.can_curve = true;
        ctx.passthrough_ok = passthrough_ok; // PSXR android
        ctx.can_flat = static_cast<bool>(opt.switch_to_flat); // PSXR desktop
        if (owner->three_d_caps) {
            ctx.three_d = owner->three_d_caps();
        }
        ctx.games = CurrentGames();
        ctx.running = game.path;
        menu.Open(ctx);
        controls.Open(ctx, &menu.MutableState());
        menu.MutableState().fast_forward = core && core->FastForward();
        FillSaves();
        // In front of the head, level, facing it (the head's yaw only).
        Fx::Vec3f head{0.0f, 0.0f, 0.0f};
        Fx::Vec3f ahead{0.0f, 0.0f, -1.0f};
        if (have_input && in.head_active) {
            head = in.head.position;
            const Fx::Vec3f f = Fx::Rotate(in.head.orientation, {0.0f, 0.0f, -1.0f});
            if (std::hypot(f.x, f.z) > 0.1f) {
                ahead = Fx::Normalized(Fx::Vec3f{f.x, 0.0f, f.z});
            }
        }
        const Fx::Vec3f at = head + ahead * kPanelDistance;
        panel = ToXr({Fx::FaceViewer(at, head, {0.0f, 1.0f, 0.0f}), at});
        // What is down now opened it, or was held: only a new press counts.
        prev = in;
        a_armed = b_armed = false;
        bumper_armed[0] = bumper_armed[1] = false;
        trigger_armed = {false, false};
        trigger_down = {false, false};
        on_panel = false;
        flick_x = flick_y = 0;
        grab.Reset();
        open = true;
        drawn = false;
        VR_LOG_INFO("shell: menu opened (%s controllers)",
                    profile == UI::Profile::Frame ? "Frame" : "Quest");
        ApplyPause();
    }

    void Close() {
        if (!open) {
            return;
        }
        open = false;
        drawn = false;
        VR_LOG_INFO("shell: menu closed");
        ApplyPause();
    }

    void Handle(const std::vector<UI::MenuEvent>& events) {
        for (const UI::MenuEvent& e : events) {
            bool changed = false;
            if (controls.Handle(e, &menu.MutableState(), &changed)) {
                if (changed) {
                    filter.SetConfig(PadConfigFor());
                }
                continue;
            }
            switch (e.action) {
            case UI::MenuAction::Close:
                Close();
                break;
            case UI::MenuAction::QuickSave:
                Request(CoreCommand::SaveState, StatePath("quick"));
                break;
            case UI::MenuAction::QuickLoad:
                Request(CoreCommand::LoadState, StatePath("quick"));
                break;
            case UI::MenuAction::SaveSlot:
                Request(CoreCommand::SaveState, StatePath("slot" + std::to_string(e.index)));
                break;
            case UI::MenuAction::LoadSlot:
                Request(CoreCommand::LoadState, StatePath("slot" + std::to_string(e.index)));
                break;
            case UI::MenuAction::Restart:
                Request(CoreCommand::Reset);
                break;
            case UI::MenuAction::Screenshot:
                Screenshot();
                break;
            case UI::MenuAction::Analog:
                Analog();
                break;
            case UI::MenuAction::Home:
                // TODO: PPSSPP's libretro core maps 12 PSP buttons and no Home (libretro.cpp),
                // and there is no HOME screen to open without the PSP's firmware.
                VR_LOG_WARNING("shell: Home: PPSSPP's libretro core has no Home button yet");
                break;
            case UI::MenuAction::FastForward:
                ToggleFastForward();
                break;
            case UI::MenuAction::Stop:
                Stop();
                break;
            case UI::MenuAction::ResetPosition:
                VR_LOG_INFO("shell: Reset Position");
                recentre = true;
                break;
            case UI::MenuAction::PlayGame:
                Play(e.path);
                break;
            case UI::MenuAction::SwitchToFlat: // PSXR desktop
                VR_LOG_INFO("shell: Switch to Flat");
                Close();
                if (opt.switch_to_flat) {
                    opt.switch_to_flat();
                }
                break;
            case UI::MenuAction::SettingChanged: {
                const auto id = static_cast<UI::SettingId>(e.index);
                VR_LOG_INFO("shell: setting %s changed", UI::GetSettingRow(id).key.c_str());
                if (id == UI::SettingId::MenuPausesGame) {
                    ApplyPause();
                } else if (id == UI::SettingId::ImmersiveMode) {
                    RefuseImmersive();
                } else if (id == UI::SettingId::FaceButtons || id == UI::SettingId::Shoulders ||
                           id == UI::SettingId::LeftStick) {
                    filter.SetConfig(PadConfigFor());
                }
                // Distance, Size and Screen Curve: the session reads the store every frame.
                break;
            }
            default:
                VR_LOG_INFO("shell: menu action %d is not wired yet", static_cast<int>(e.action));
                break;
            }
        }
    }

    /// The beam's hand: the one whose trigger was pressed last.
    void Pointer(const Fx::InputFrame& in, FrameOverlay* out) {
        // The Frame's grips move the menu first (Quest's change tabs, Pad).
        if (profile == UI::Profile::Frame) {
            if (const auto moved =
                    grab.Update(in, {FromXr(panel), kPanelWidth, kPanelHeight, true, 0.0f})) {
                panel = ToXr(*moved);
            }
        }
        const Fx::PanelQuad quad{FromXr(panel), kPanelWidth, kPanelHeight, true, 0.0f};
        std::array<Fx::QuadHit, 2> hits{};
        for (int h = 0; h < 2; h++) {
            const Fx::HandInput& hand = in.hand[static_cast<size_t>(h)];
            const bool was = trigger_down[static_cast<size_t>(h)];
            trigger_down[static_cast<size_t>(h)] = hand.trigger > (was ? kTriggerOff : kTriggerOn);
            if (!trigger_down[static_cast<size_t>(h)]) {
                trigger_armed[static_cast<size_t>(h)] = true;
            }
            if (hand.active) {
                hits[static_cast<size_t>(h)] = Fx::IntersectQuad(Fx::RayFromPose(hand.aim), quad);
                if (!was && trigger_down[static_cast<size_t>(h)]) {
                    pointer_hand = h;
                }
            }
        }
        const size_t p = static_cast<size_t>(pointer_hand);
        const Fx::HandInput& hand = in.hand[p];
        const Fx::QuadHit& hit = hits[p];
        const bool on = hand.active && hit.in_bounds;
        if (on) {
            Handle(menu.Pointer(hit.u * UI::VrMenu::WIDTH, hit.v * UI::VrMenu::HEIGHT,
                                trigger_down[p] && trigger_armed[p]));
        } else if (on_panel) {
            Handle(menu.Pointer(-1.0f, -1.0f, false));
        }
        on_panel = on;
        // The beams: the pointing hand's at full strength, the other one's faint.
        if (open) {
            std::array<std::optional<Fx::Vec3f>, 2> ends;
            for (int h = 0; h < 2; h++) {
                if (hits[static_cast<size_t>(h)].in_bounds) {
                    ends[static_cast<size_t>(h)] = hits[static_cast<size_t>(h)].point_world;
                }
            }
            Beams(in, ends, pointer_hand, out);
        }
    }

    /// The beams (PSXR display: for the menu and PSXR's window): each active hand's, ending
    /// where it meets a panel (`ends`) or kBeamLength out; `strong`'s at full strength.
    void Beams(const Fx::InputFrame& in, const std::array<std::optional<Fx::Vec3f>, 2>& ends,
               int strong, FrameOverlay* out) {
        const Fx::Posef head = in.head_active ? in.head : Fx::Posef{{0, 0, 0, 1}, {0, 0, 0}};
        for (int h = 0; h < 2; h++) {
            const Fx::HandInput& hh = in.hand[static_cast<size_t>(h)];
            if (!hh.active) {
                continue;
            }
            const Fx::Ray ray = Fx::RayFromPose(hh.aim);
            const Fx::Vec3f end = ends[static_cast<size_t>(h)]
                                      ? *ends[static_cast<size_t>(h)]
                                      : ray.origin + ray.direction * kBeamLength;
            const auto beam = FrameXr::Vis::PlaceBeam(ray.origin, end, head, kBeamWidth);
            // An idle controller's beam fades out (HandActivity), and back when it is used.
            const auto level =
                FrameXr::Vis::BeamLevel(activity[static_cast<size_t>(h)].Beam() *
                                        (h == strong ? 1.0f : 0.35f));
            if (!beam || !level) {
                continue;
            }
            OverlayQuad& q = out->quads[static_cast<size_t>(kQuadBeam + h)];
            q.visible = true;
            q.image = OverlayImage::Beam;
            q.pose = ToXr(beam->pose);
            q.width_m = beam->width;
            q.height_m = beam->length;
            q.rect = {{*level * FrameXr::Vis::kBeamTexWidth, 0},
                      {FrameXr::Vis::kBeamTexWidth, FrameXr::Vis::kBeamTexHeight}};
        }
    }

    /// PSXR display: PSXR's Qt window (vr/qt_mirror/window_panel.h), with the beams on it and
    /// its dots. True when it shows.
    bool Window(const FrameInput& fin, const Fx::InputFrame& in, FrameOverlay* out) {
        const WindowPanel::Shown shown =
            WindowPanel::Frame(fin, in, fin.have_input, out, 0.02f);
        if (!shown.visible || !fin.have_input) {
            return shown.visible;
        }
        std::array<std::optional<Fx::Vec3f>, 2> ends;
        int strong = -1;
        for (int h = 0; h < 2; h++) {
            const Fx::HandInput& hand = in.hand[static_cast<size_t>(h)];
            if (!hand.active) {
                continue;
            }
            const Fx::Ray ray = Fx::RayFromPose(hand.aim);
            float best = 1e9f;
            const auto hit = [&](const XrPosef& pose, float w, float hgt) {
                const Fx::QuadHit q = Fx::IntersectQuad(ray, {FromXr(pose), w, hgt, true, 0.0f});
                if (q.in_bounds && q.t < best) {
                    best = q.t;
                    ends[static_cast<size_t>(h)] = q.point_world;
                }
            };
            hit(shown.pose, shown.width_m, shown.height_m);
            if (shown.keyboard_visible) {
                hit(shown.keyboard_pose, shown.keyboard_width_m, shown.keyboard_height_m);
            }
            if (ends[static_cast<size_t>(h)] && (strong < 0 || h == pointer_hand)) {
                strong = h;
            }
        }
        Beams(in, ends, strong < 0 ? pointer_hand : strong, out);
        return true;
    }

    /// The pad in the menu: B and the bumpers always; the D-Pad, the stick and A only while the
    /// beam is off the panel. A acts when let go.
    void Pad(const Fx::InputFrame& in) {
        UI::MenuPad pad;
        const bool quest = profile == UI::Profile::Quest;
        // Quest has no bumpers: the grips change tabs.
        const bool bumper[2] = {quest ? in.hand[0].grip > kTriggerOn : in.hand[0].bumper,
                                quest ? in.hand[1].grip > kTriggerOn : in.hand[1].bumper};
        for (int h = 0; h < 2; h++) {
            if (!bumper[h]) {
                bumper_armed[h] = true;
            } else if (bumper_armed[h]) {
                bumper_armed[h] = false;
                pad.tab = h == 0 ? -1 : 1;
            }
        }
        if (!in.b) {
            b_armed = true;
        } else if (b_armed) {
            b_armed = false;
            pad.b = true;
        }
        if (!on_panel) {
            pad.dx = in.dpad_right && !prev.dpad_right ? 1 : in.dpad_left && !prev.dpad_left ? -1 : 0;
            pad.dy = in.dpad_down && !prev.dpad_down ? 1 : in.dpad_up && !prev.dpad_up ? -1 : 0;
            const int fx = Flick(in.hand[0].stick.x, &flick_x);
            const int fy = Flick(-in.hand[0].stick.y, &flick_y);
            pad.dx = pad.dx != 0 ? pad.dx : fx;
            pad.dy = pad.dy != 0 ? pad.dy : fy;
            if (in.a) {
                a_armed = a_armed || !prev.a;
            } else if (a_armed) {
                a_armed = false;
                pad.a = true;
            }
        }
        if (pad.dx || pad.dy || pad.a || pad.b || pad.tab) {
            Handle(menu.Pad(pad));
        }
    }

    /// Where a scripted beam has to point (panel dp, from the top left): the rail, the tiles and
    /// buttons, the games and a popup's options.
    static void LogPlaces(const char* what, const std::vector<UI::MenuWidget>& widgets,
                          bool popup_only = false) {
        using Kind = UI::MenuWidget::Kind;
        for (const UI::MenuWidget& w : widgets) {
            const bool popup = w.item == UI::MenuItem::PopupOption;
            if (popup || (!popup_only && (w.kind == Kind::Rail || w.kind == Kind::Tile ||
                                          w.kind == Kind::Button || w.kind == Kind::GameTile))) {
                VR_LOG_INFO("shell: menu %s: \"%s\" (item %d, %d) at %.0f,%.0f dp", what,
                            w.label.empty() ? w.value.c_str() : w.label.c_str(),
                            static_cast<int>(w.item), w.index, w.rect.Cx(),
                            (w.rect.y0 + w.rect.y1) * 0.5f);
            }
        }
    }

    /// PSXR_MENU_PLACES: every widget (and a segmented row's choices), panel dp.
    static void LogAllPlaces(const std::string& page, const std::vector<UI::MenuWidget>& widgets) {
        for (const UI::MenuWidget& w : widgets) {
            std::string choices;
            if (!w.options.empty() && w.control.W() > 0.0f) {
                const std::vector<float> e =
                    FrameXr::Menu::Kit(1.0f).SegmentEdges(w.control, w.options);
                for (std::size_t i = 0; i + 1 < e.size() && i < w.options.size(); i++) {
                    char b[96];
                    std::snprintf(b, sizeof b, " [%s %.0f]", w.options[i].c_str(),
                                  (e[i] + e[i + 1]) * 0.5f);
                    choices += b;
                }
            }
            VR_LOG_INFO("shell: places %s: kind %d item %d,%d \"%s\" at %.0f,%.0f%s%s",
                        page.c_str(), static_cast<int>(w.kind), static_cast<int>(w.item), w.index,
                        w.label.empty() ? w.value.c_str() : w.label.c_str(), w.rect.Cx(),
                        (w.rect.y0 + w.rect.y1) * 0.5f, w.disabled ? " (disabled)" : "",
                        choices.c_str());
        }
    }

    void SweepPicture(uint64_t frame) {
        const SweepPage& page = kSweep[sweep_step];
        const std::string path = opt.sweep_dir + "/menu-" + page.name + ".png";
        const std::vector<UI::MenuWidget> widgets = UI::VrMenu::Layout(menu.State());
        std::string missed;
        const auto [reached, total] = PadReach(widgets, &missed);
        const bool ok = Png::Write(path, renderer->Front(), true);
        VR_LOG_INFO("shell: menu sweep %s (xr frame %llu): %s%s; %zu widgets; pad reaches %d/%d%s%s",
                    page.name, static_cast<unsigned long long>(frame), ok ? "" : "can't write ",
                    path.c_str(), widgets.size(), reached, total, missed.empty() ? "" : " (MISSES ",
                    missed.empty() ? "" : (missed + ")").c_str());
        LogPlaces(page.name, widgets);
    }

    /// Test: opens the menu at opt.sweep_at and takes each page's picture kSweepFrames later.
    /// Nothing on a page is pressed.
    void Sweep(const FrameInput& in) {
        constexpr int kPages = static_cast<int>(std::size(kSweep));
        if (opt.sweep_at == 0 || sweep_step >= kPages || in.frame < opt.sweep_at) {
            return;
        }
        if (sweep_step < 0) {
            if (!open) {
                Open(*in.input, in.have_input);
            }
            sweep_step = 0;
        } else if (in.frame >= sweep_next && drawn && renderer->Taken() == posted_seq) {
            // The picture of the page as it is now has come in (the drawing thread's).
            SweepPicture(in.frame);
            if (++sweep_step >= kPages) {
                VR_LOG_INFO("shell: menu sweep done, %d pages", kPages);
                Close();
                return;
            }
        } else {
            return;
        }
        menu.GoTo(kSweep[sweep_step].tab);
        menu.MutableState().page = kSweep[sweep_step].page;
        sweep_next = in.frame + kSweepFrames;
    }
};

VrShell::VrShell(ShellOptions options) : s{std::make_unique<State>(this, std::move(options))} {}

VrShell::~VrShell() = default;

ShellGame GameFor(const std::string& path, const std::string& states_dir) {
    ShellGame g;
    g.path = Games::NormalPath(path);
    g.states_dir = states_dir;
    const Games::DiscId id = Games::ReadDiscId(path);
    g.title = Games::EntryFor(path, id).title;
    if (!id.serial.empty()) {
        g.key = id.serial;
        VR_LOG_INFO("shell: %s is %s %s (%s)", path.c_str(), Games::DiscSystemName(id.system),
                    id.serial.c_str(), id.how.c_str());
    } else {
        g.key = Games::FileStem(path);
        VR_LOG_INFO("shell: no serial for %s (%s): per-game settings and states go by its file "
                    "name, \"%s\"",
                    path.c_str(), id.how.c_str(), g.key.c_str());
    }
    return g;
}

void VrShell::SetCore(CoreControl* core, const ShellGame& game) {
    std::scoped_lock lock{core_mutex};
    State& st = *s;
    st.core = core;
    st.game = game;
    st.paused_by_menu = false;
    if (core) {
        st.user_stop = st.playing_next = st.open_games = false;
        st.filter.SetConfig(st.PadConfigFor());
        st.display_check = true;
        VR_LOG_INFO("shell: %s \"%s\", states in %s", core->Console(), game.key.c_str(),
                    game.states_dir.c_str());
    } else {
        // Close Game: the Games tab, to pick the next one (not when one is on its way).
        st.open_games = st.user_stop && !st.playing_next;
        st.user_stop = st.playing_next = false;
        st.menu.MutableState().fast_forward = false;
    }
}

void VrShell::SetThreeDCaps(std::function<ThreeDCaps()> caps) {
    std::scoped_lock lock{core_mutex};
    three_d_caps = std::move(caps);
}

void VrShell::SetStereoToggle(std::function<void()> toggle) {
    std::scoped_lock lock{core_mutex};
    stereo_toggle = std::move(toggle);
}

void VrShell::SetGames(FrameXr::Menu::GamesList games) {
    std::scoped_lock lock{s->games_mutex};
    size_t ps1 = 0, ps2 = 0, psp = 0;
    if (games) {
        for (const FrameXr::Menu::GameEntry& g : games->games) {
            ps1 += g.system == FrameXr::Menu::GameSystem::PS1;
            ps2 += g.system == FrameXr::Menu::GameSystem::PS2;
            psp += g.system == FrameXr::Menu::GameSystem::PSP;
        }
    }
    VR_LOG_INFO("shell: the Games tab lists %zu games (PS1 %zu, PS2 %zu, PSP %zu)",
                games ? games->games.size() : size_t{0}, ps1, ps2, psp);
    s->games = std::move(games);
    s->games_new = true;
}

ShellPad VrShell::Pad() const {
    std::scoped_lock lock{pad_mutex};
    return pad;
}

void VrShell::OnFrame(const FrameInput& in, FrameOverlay* out) {
    std::scoped_lock lock{core_mutex};
    State& st = *s;
    st.passthrough_ok = in.passthrough_ok; // PSXR android
    {
        std::deque<CoreCommandResult> results;
        {
            std::scoped_lock done_lock{done_mutex};
            results.swap(done);
        }
        for (const CoreCommandResult& r : results) {
            VR_LOG_INFO("shell: %s %s%s%s", CommandName(r.command), r.ok ? "ok" : "failed",
                        r.detail.empty() ? "" : ": ", r.detail.c_str());
            if (st.open && r.command == CoreCommand::SaveState) {
                st.FillSaves();
            }
        }
    }
    // The store changed (the Qt pages, or the menu): the pad's config and the menu's values again.
    if (st.store_changed.exchange(false)) {
        st.filter.SetConfig(st.PadConfigFor());
        if (st.open) {
            st.menu.Refresh();
            st.controls.Refresh(&st.menu.MutableState());
        }
    }
    const float seconds =
        st.last_ns != 0 ? static_cast<float>(in.now_ns - st.last_ns) * 1e-9f : 0.0f;
    st.last_ns = in.now_ns;
    // The core names its console once it loaded the game.
    const std::string console = st.core ? st.core->Console() : "";
    if (in.profile != st.profile_path || console != st.console) {
        st.profile_path = in.profile;
        st.console = console;
        st.profile = ProfileOf(in.profile);
        st.filter.SetConfig(st.PadConfigFor());
    }
    static const Fx::InputFrame kNone{};
    const Fx::InputFrame& input = in.have_input && in.input ? *in.input : kNone;
    if (!in.have_input && st.had_input) {
        st.filter.Reset(); // not FOCUSED: nothing held counts
    }
    st.had_input = in.have_input;

    ShellPad game_pad;
    if (in.have_input) {
        const In::PadOutput o =
            st.filter.Update(Controllers(input, st.profile), in.now_ns, st.open);
        game_pad.joypad = o.joypad;
        // PSXR_PAD_LOG=1: every change of the game's buttons and every shortcut, for scripted
        // mock runs.
        static const bool pad_log = std::getenv("PSXR_PAD_LOG") != nullptr;
        if (pad_log) {
            const In::PadEvents& e = o.events;
            if (o.joypad != st.logged_joypad || e.open_menu || e.stop || e.quick_save ||
                e.quick_load || e.fast_forward || e.stereo_or_immersive || e.reset_view ||
                e.vr_or_flat || e.left_stick_mode_toggle) {
                VR_LOG_INFO("shell: pad %04x%s%s%s%s%s%s%s%s%s", o.joypad,
                            e.open_menu ? " open_menu" : "", e.stop ? " stop" : "",
                            e.quick_save ? " quick_save" : "", e.quick_load ? " quick_load" : "",
                            e.fast_forward ? " fast_forward" : "",
                            e.stereo_or_immersive ? " stereo_or_immersive" : "",
                            e.reset_view ? " reset_view" : "", e.vr_or_flat ? " vr_or_flat" : "",
                            e.left_stick_mode_toggle ? " left_stick" : "");
                st.logged_joypad = o.joypad;
            }
        }
        game_pad.analog[0][0] = o.left_x;
        game_pad.analog[0][1] = o.left_y;
        game_pad.analog[1][0] = o.right_x;
        game_pad.analog[1][1] = o.right_y;
        if (o.events.open_menu) {
            if (st.open) {
                st.Close();
            } else {
                st.Open(input, true);
                // PSXR qt-cores: no game (pcsx2-qt idle in VR): the Games tab, a game's buttons
                // would do nothing.
                if (!st.core) {
                    st.menu.GoTo(UI::MenuTab::Games);
                }
            }
        } else if (!st.open && o.events.quick_save) {
            st.Request(CoreCommand::SaveState, st.StatePath("quick"));
        } else if (!st.open && o.events.quick_load) {
            st.Request(CoreCommand::LoadState, st.StatePath("quick"));
        } else if (!st.open && o.events.stop) {
            VR_LOG_INFO("shell: View held: close game");
            st.Stop();
        } else if (!st.open && o.events.fast_forward) {
            st.ToggleFastForward();
        } else if (!st.open && o.events.reset_view) {
            VR_LOG_INFO("shell: reset the screen (pad)");
            st.recentre = true;
        } else if (!st.open && o.events.stereo_or_immersive) {
            st.StereoToggle();
        } else if (!st.open && o.events.vr_or_flat && st.opt.switch_to_flat) {
            VR_LOG_INFO("shell: VR or Flat (pad): Flat");
            st.opt.switch_to_flat(); // PSXR desktop
        }
    }
    if (st.close_menu.exchange(false) && st.open) {
        st.Close(); // PSXR desktop: Flat took the game
    }
    if (st.display_check.exchange(false)) {
        st.RefuseImmersive();
    }
    out->recentre_screen = std::exchange(st.recentre, false);
    if (st.open_games && !st.open && in.have_input) {
        st.open_games = false;
        st.Open(input, true);
        st.menu.GoTo(UI::MenuTab::Games);
    }
    {
        std::scoped_lock games_lock{st.games_mutex};
        if (st.games_new && st.open) {
            st.games_new = false;
            st.menu.MutableState().games.list = st.games;
            st.menu.MutableState().games.UpdateShown();
        }
    }
    {
        std::scoped_lock pad_lock{pad_mutex};
        pad = game_pad;
    }

    for (int h = 0; h < 2; h++) {
        Fx::HandInput hand = input.hand[static_cast<size_t>(h)];
        hand.active = in.have_input && hand.active;
        st.activity[static_cast<size_t>(h)].Update(in.now_ns, hand,
                                                   in.have_input && HandUsed(input, h, st.profile));
    }
    st.Sweep(in);
    // The menu's swapchain and the beams' picture before it first opens: that frame only copies.
    if (!st.beam_sent) {
        st.beam_sent = true;
        const FrameXr::Menu::Canvas& front = st.renderer->Front();
        OverlayPixels& panel = out->upload[static_cast<int>(OverlayImage::Panel)];
        panel.width = static_cast<uint32_t>(front.w);
        panel.height = static_cast<uint32_t>(front.h);
        panel.prepare = true;
        out->upload[static_cast<int>(OverlayImage::Beam)] = {
            st.beam_art.data(),
            static_cast<uint32_t>(FrameXr::Vis::kBeamLevels * FrameXr::Vis::kBeamTexWidth),
            static_cast<uint32_t>(FrameXr::Vis::kBeamTexHeight)};
    }
    if (st.open && in.have_input) {
        st.Pointer(input, out);
        if (st.open) {
            st.Pad(input);
        }
        // Edit Controls: a control listens for a press on the controllers; that press is its
        // answer, not the menu's.
        if (st.open && st.controls.IsListening()) {
            bool changed = false;
            const bool on_cancel = st.menu.State().hover == UI::MenuItem::EditCancel;
            if (st.controls.Update(Controllers(input, st.profile), seconds, on_cancel,
                                   &st.menu.MutableState(), &changed)) {
                st.menu.SwallowPress();
                st.a_armed = false;
            }
            if (changed) {
                st.filter.SetConfig(st.PadConfigFor());
            }
        }
        st.prev = input;
        // Test aid (PSXR_MENU_PLACES=1): every control's place, once each time the page changes
        // (tab, section, page, an open drop-down, scroll), for scripted beams in mock runs.
        static const bool places_log = std::getenv("PSXR_MENU_PLACES") != nullptr;
        if (places_log) {
            const UI::MenuState& ms = st.menu.State();
            const std::string page =
                std::to_string(static_cast<int>(ms.tab)) + "/" +
                std::to_string(static_cast<int>(ms.section)) + "/" +
                std::to_string(static_cast<int>(ms.page)) + "/" +
                std::to_string(static_cast<int>(ms.open_setting)) + "/" +
                std::to_string(static_cast<int>(ms.games.popup)) + "/" +
                [&ms] {
                    const auto list = UI::VrMenu::GetList(ms);
                    return list ? std::to_string(static_cast<int>(UI::GetScroll(ms, *list))) : "-";
                }();
            if (page != st.logged_page) {
                st.logged_page = page;
                State::LogAllPlaces(page, UI::VrMenu::Layout(ms));
            }
        }
        // Test aid: where a popup's options are, once each time one opens.
        const auto popup = st.menu.State().games.popup;
        if (popup != st.logged_popup) {
            st.logged_popup = popup;
            if (popup != UI::MenuGames::Popup::None) {
                State::LogPlaces("popup", UI::VrMenu::Layout(st.menu.State()), true);
            }
        }
    }
    if (!st.open) {
        out->quads = {}; // a click that closed it: no beams either
        st.Toast(in, input, out);
        return;
    }
    // The drawing thread draws a state that changed; the newest finished picture is uploaded.
    const UI::MenuState& state = st.menu.State();
    if (!st.drawn || !(state == st.drawn_state)) {
        st.drawn_state = state;
        st.posted_seq = st.renderer->Post(state);
        if (!st.drawn) {
            st.open_seq = st.posted_seq;
            st.fresh = true;
        }
        st.drawn = true;
    }
    const FrameXr::Menu::Canvas* c = st.renderer->Take();
    if (c && st.renderer->Taken() >= st.open_seq) {
        out->upload[static_cast<int>(OverlayImage::Panel)] = {
            c->px.data(), static_cast<uint32_t>(c->w), static_cast<uint32_t>(c->h), st.fresh};
        st.fresh = false;
        const UI::MenuRenderer::Stats stats = st.renderer->GetStats();
        if (stats.draws >= st.draws_logged + 50 || st.draws_logged == 0) {
            st.draws_logged = stats.draws;
            VR_LOG_INFO("shell: menu drawn %llu times (drawing thread), the last one %.1f ms, at "
                        "most %.1f ms",
                        static_cast<unsigned long long>(stats.draws), stats.last_ms, stats.max_ms);
        }
    }
    OverlayQuad& q = out->quads[kQuadPanel];
    q.visible = st.renderer->Taken() >= st.open_seq; // not the picture of an earlier opening
    q.image = OverlayImage::Panel;
    q.pose = st.panel;
    q.width_m = kPanelWidth;
    q.height_m = kPanelHeight;
    st.Toast(in, input, out);
}

void VrShell::GameEnded(const std::string& reason) {
    {
        std::scoped_lock lock{core_mutex};
        VR_LOG_INFO("shell: the game ended on its own%s%s: the Games tab", reason.empty() ? "" : ": ",
                    reason.c_str());
        s->open_games = true;
    }
    if (!reason.empty()) {
        ShowToast(reason);
    }
}

void VrShell::CloseMenu() {
    s->close_menu = true;
}

void VrShell::ShowToast(const std::string& text) {
    VR_LOG_INFO("shell: toast \"%s\"", text.c_str());
    std::scoped_lock lock{s->toast_mutex};
    s->toast_text = text;
    s->toast_new = true;
}

} // namespace PSXR::VR
