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

#include "common/cpu_affinity.h" // PSXR next-picture: Use All CPU Cores (vr_shared)
#include "frame_xr/input/controls_in_use.h" // PSXR next-scale: the tooltips' controls
#include "frame_xr/input/geometry.h"
#include "frame_xr/immersive_layout.h" // PSXR next-scale: World Scale's grip (Adjuster)
#include "frame_xr/immersive_names.h" // PSXR next-picture: Black Frame Insertion's toast
#include "frame_xr/optimize_probe.h"
#include "frame_xr/motion_clarity.h" // PSXR next-picture: Black Frame Insertion's note (UnevenHz)
#include "frame_xr/menu/md3.h"
#include "vr/achievements/achievement_words.h"
#include "vr/calendar.h"
#include "vr/controls/controls_page.h"
#include "vr/covers/cover_feed.h" // PSXR covers: a tile's Options
#include "vr/diorama/core_layers_state.h"
#include "vr/foveation/foveation_state.h"
#include "vr/framegen/dll_files.h"
#include "vr/input/gamepad_store.h"
#include "vr/input/gamepads.h"
#include "vr/input/pad_filter.h"
#include "vr/log.h"
#include "vr/menu/menu_settings.h"
#include "vr/menu/toast_fit.h"
#include "vr/platform.h"
#include "vr/ui/hud_toast.h"
#include "vr/shell/screen_grab.h"
#include "vr/shell/mem_warn.h" // PSXR next-memory
#include "vr/pointer/beam.h"
#include "vr/pointer/panel_grab.h"
#include "vr/qt_mirror/window_panel.h" // PSXR display
#include "vr/refresh_rate.h"
#include "vr/settings_keys.h"
#include "vr/online/romm_session.h"       // PSXR online: its toasts
#include "vr/mods/mods_bus.h"             // PSXR next-files: the service's toasts, a shader pick
#include "vr/shared_menu/menu_keyboard.h" // PSXR next-files
#include "vr/shared_menu/menu_panel.h"
#include "vr/shared_menu/menu_rows.h"
#include "vr/shared_menu/stats_source.h"
#include "vr/stereo/eye_convergence.h"
#include "vr/stereo/immersive_resolution.h"
#include "vr/stereo/immersive_window.h"
#include "vr/stereo/lens_scale.h"
#include "vr/stereo/world_scale.h" // PSXR next-scale
#include "vr/dynamic_res.h" // PSXR next-scale: the GPU timer while Show Stats is on, the GPU stat
#include "vr/shell/autosave.h"        // PSXR next-controls
#include "vr/shell/autosave_thumbs.h"
#include "vr/shell/disc_id.h"
#include "vr/shell/game_scan.h"
#include "vr/vis/stats_overlay.h" // PSXR next-visuals
#include "frame_xr/vis/model_file.h" // PSXR next-visuals: ModelInputs' order
#include "vr/layer_plan.h"

namespace PSXR::VR {

namespace {

namespace In = PSXR::VR::Input;
namespace UI = PSXR::VR::UI;
namespace Fx = FrameXr::Input;
using Clock = std::chrono::steady_clock;

namespace Menu = FrameXr::Menu;
// Azahar VR's in-game menu (controls.cpp): 1.2 m in front of the head, 0.8 m wide a metre away.
constexpr float kMenuDistance = 1.2f;
constexpr float kMenuWidthPerMetre = 0.8f;
constexpr float kPanelWidth = kMenuWidthPerMetre * kMenuDistance;
// Azahar VR's controls.cpp: Menu held 1 s opens and closes the menu, View held 1.5 s stops.
constexpr int64_t kMenuHoldNs = 1'000'000'000;
constexpr int64_t kStopHoldNs = 1'500'000'000;
constexpr const char* kStoppingText = "Stopping...";
constexpr float kBeamWidth = 0.008f;  // Azahar VR's visuals.cpp
constexpr float kBeamLength = 2.0f;   // a ray that misses the panel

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
    case CoreCommand::Thumbnail:
        return "thumbnail";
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

/// PSXR next-controls: what a state request was for, so its answer does the right thing (Azahar's
/// autosave Reason, its Undo Load file, the card's picture).
enum StateTag : int {
    kTagNone,
    kTagTimer,
    kTagMenuOpen,
    kTagQuit,
    kTagUndoSave, ///< the moment before a load
    kTagLoad,     ///< a slot's, the quick save's or an autosave's load
    kTagUndoLoad,
    kTagThumb, ///< an autosave's picture
};

int TagOf(Autosave::Reason reason) {
    switch (reason) {
    case Autosave::Reason::Timer:
        return kTagTimer;
    case Autosave::Reason::MenuOpen:
        return kTagMenuOpen;
    case Autosave::Reason::Quit:
        return kTagQuit;
    }
    return kTagNone;
}

int64_t SteadyMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch())
        .count();
}

/// PSXR next-visuals: the head as Azahar VR's LatestViewPose gives it, LOCAL space: the view space
/// the actions located, else (not focused) between the eyes the session located last frame.
bool HeadNow(const FrameInput& in, Fx::Posef* head) {
    if (in.have_input && in.input && in.input->head_active) {
        *head = in.input->head;
        return true;
    }
    if (in.eyes_valid) {
        const XrPosef& a = in.eyes[0].pose;
        const XrPosef& b = in.eyes[1].pose;
        *head = {{a.orientation.x, a.orientation.y, a.orientation.z, a.orientation.w},
                 {(a.position.x + b.position.x) * 0.5f, (a.position.y + b.position.y) * 0.5f,
                  (a.position.z + b.position.z) * 0.5f}};
        return true;
    }
    return false;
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
    const std::tm tm = Calendar::Local(tt);
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &tm);
    return text;
}

/// Azahar VR's VrUi::Hold (controls.cpp): a button held `need` fires once; held from before
/// (armed false) it must be let go first.
struct Hold {
    bool armed = false;
    bool down = false;
    bool fired = false;
    int64_t since = 0;
    bool Update(bool pressed, int64_t now, int64_t need) {
        if (!pressed) {
            armed = true;
            down = false;
            return false;
        }
        if (!armed) {
            return false;
        }
        if (!down) {
            down = true;
            since = now;
            fired = false;
        }
        if (!fired && now - since >= need) {
            fired = true;
            return true;
        }
        return false;
    }
};

} // namespace

struct VrShell::State {
    VrShell* owner;
    ShellOptions opt;
    // PSXR display: Azahar VR's toast (ShowToast), drawn on this thread when it changes.
    UI::HudToast hud;
    std::atomic<bool> close_menu{false}; ///< CloseMenu
    std::atomic<bool> toggle_menu{false}; ///< ToggleMenu
    /// PSXR display: Azahar VR's grip on the game's screen and its place per game.
    ScreenGrab screen_grab;
    /// PSXR next-scale: Azahar VR's grip in its Full modes (immersive.cpp OnGameInput): in
    /// Immersive a grip moves the window up and down with the hand (`world_place.pitch_deg`), and that
    /// hand's stick forward or back changes World Scale (the Adjuster's world_ratio), the game's own
    /// values written when it is let go. World Scale while it holds is `world_live` (eased to the core
    /// each frame).
    FrameXr::Immersive::Layout::Adjuster world_grip;
    FrameXr::Immersive::Layout::Placement world_place;
    FrameXr::Immersive::Names::WorldScaleToastGate world_toast;
    float world_live = -1.0f;   ///< the grip's World Scale, -1 while no grip holds
    long world_toasted = -1;    ///< Azahar's world_toasted: the stick changed it this grab
    bool world_grabbed = false; ///< a grip held it on the frame before
    /// Azahar VR's other grips there, for a picture that is a window of the game's own (lens_scale.h):
    /// the stick sideways is Screen Size (`world_place.size`), both grips and the D-pad Horizontal and
    /// Vertical Scale, latched until both are up.
    FrameXr::Immersive::Layout::ScaleChord scale_chord;
    Fx::ScreenRig::DpadNudger scale_nudger;
    FrameXr::Immersive::Names::WorldScaleToastGate size_toast;
    float grab_size = 1.0f;     ///< Screen Size as the grip took it
    float grab_pitch = 0.0f;    ///< and the window's height
    int64_t place_reset_ns = 0; ///< the right stick's click held with a grip: since when (-1: done)
    int place_hand = -1;        ///< the hand holding the window, or that put it back and still grips
    bool immersive_on = false;  ///< ImmersiveNow's answer this frame
    FrameXr::Immersive::Layout::ViewSettle view_settle; ///< the view the window stands in the middle of
    float game_lens = 0.0f, lens_last = 0.0f; ///< the game's own lens, half its width (WindowFrame)
    int lens_held = 0;
    int64_t world_last_ns = 0;
    ThreeDCaps world_caps;      ///< the core's Immersive, asked once a second
    int64_t world_caps_ns = 0;

    /// The toast's quad (the last of the overlay's), and its picture when it is new: Azahar VR's
    /// hud.cpp (vr/ui/hud_toast.h).
    void Toast(const FrameInput& in, FrameOverlay* out) {
        hud.Frame(in, out);
    }
    In::PadFilter filter;
    // PSXR next: Azahar VR's in-game menu (vr_shared), its panel and input (shared_menu).
    SharedMenu::Panel menu;
    /// PSXR next-files: Azahar's game keyboard over the menu (Search, Add Cheat), on the menu's
    /// image in its place while it shows.
    SharedMenu::SwkbdPanel swkbd{opt.px_per_dp};
    bool swkbd_shown = false;
    SharedMenu::HostState host; ///< what the menu shows of the game (FillHost)
    int64_t game_3d_ms = 0; ///< when FillGame3D last asked
    std::atomic<bool> store_changed{false}; ///< from any thread (the Qt pages)
    int store_subscription = 0;
    uint32_t logged_joypad = 0; ///< PSXR_PAD_LOG
    std::vector<uint32_t> beam_art;
    bool beam_sent = false;

    CoreControl* core = nullptr;
    ShellGame game;
    UI::Profile profile = UI::Profile::Frame;
    std::string profile_path;
    bool passthrough_ok = false; // PSXR android: the session's FrameInput
    int64_t display_period_ns = 0; // PSXR next-picture: Black Frame Insertion's note
    bool can_curve = true;       // PSXR next-rows: the session's FrameInput
    // PSXR next-rows: the Stats tab's rows, once a second while the menu is open.
    SharedMenu::StatsSource stats_source;
    /// PSXR next-visuals: Azahar VR's stats panel (Show Stats: In Front, beside the menu, On
    /// Wrist), from the same rows.
    Vis::StatsOverlay stats{*opt.settings};
    int64_t stats_at_ns = 0;
    int64_t stats_shown_ns = 0; // PSXR next-scale: Show Stats read for the GPU timer
    double display_hz = -1.0;
    uint32_t late_frames = 0;
    bool screen_logged = false;  // PSXR next-rows: the screen as last logged
    ScreenShown screen_seen;
    std::string console;
    bool had_input = false;
    bool pad_digital = false; ///< CoreControl::PadDigital as the pad's config has it
    /// The gamepads the host polls (vr/input/gamepads.h), beside the headset's controllers.
    In::Gamepads gamepads;
    std::vector<In::GamepadState> gamepad_states;
    In::MenuPad menu_pad; ///< what they hold for the menu this frame
    int analog_from = -1; ///< the pad's mode when Analog was pressed, until it changes

    bool paused_by_menu = false;
    bool fresh = false; ///< the next picture shown is the first since the menu opened
    // Azahar VR's controls.cpp: Menu and View held while the menu is open; "Stopping..." shown.
    Hold menu_hold;
    Hold view_hold;
    bool stopping_shown = false;
    Fx::PanelGrab grab; ///< a Frame grip moves the menu (Azahar VR's)
    /// When each controller was last used or moved: an idle one's beam fades (Azahar VR's).
    std::array<FrameXr::Vis::HandActivity, 2> activity{};
    int pointer_hand = 1; ///< PSXR's window: the hand that pointed last
    /// PSXR display: the in-game menu shows PSXR's window (Azahar's menu_window), the panel closed
    /// until it goes back (WindowPanel::MenuWindow).
    bool in_window = false;
    uint64_t last_frame = 0; ///< the session's frame seen last (a new session starts lower)

    // The Games tab's list (SetGames, any thread).
    std::mutex games_mutex;
    FrameXr::Menu::GamesList games;
    bool games_new = false;
    /// PSXR covers: the question over the menu (Azahar's SetInGameMenuNotice) and its answer;
    /// games_mutex.
    FrameXr::Menu::ModsDialog notice;
    std::function<void(int)> notice_answer; ///< 1 confirm, 0 cancel, 2 extra (next-memory)
    bool notice_new = false;
    /// PSXR next-memory: Azahar's memwarn (MemoryEvent): the watch's events for the XR thread
    /// (mem_mutex); the question asked (its pause, whether it opened the menu, Turn Off Custom
    /// Textures offered and what it does).
    struct MemEvent {
        FrameXr::MemWatch::Action action;
        uint64_t used, max, texture_bytes;
        std::function<void()> textures_off;
    };
    std::mutex mem_mutex;
    std::deque<MemEvent> mem_events;
    bool mem_asking = false, mem_opened_menu = false, mem_textures = false;
    std::function<void()> mem_textures_off;
    std::string mem_test_answer; ///< PSXR_TEST_MEMWARN_ANSWER="textures|resume|stop:SECONDS"
    int64_t mem_test_at_ms = 0;
    /// Close Game: the menu opens on the Games tab once the core is gone (SetCore(null)).
    bool user_stop = false, playing_next = false, open_games = false;
    bool recentre = false; ///< Reset Position, sent with this frame's overlay
    /// A Display value changed somewhere (the menu, the Qt pages, the command line): checked on
    /// the XR thread for an Immersive no core has.
    std::atomic<bool> display_check{true};
    int display_subscription = 0;

    // PSXR next-controls: Azahar VR's autosave (autosave.h) and Undo Load.
    Autosave::Scheduler autosave;
    Autosave::FailureNotice autosave_failures;
    AutosaveThumbs thumbs;
    int64_t autosave_unit_ms = 60'000; ///< PSXR_AUTOSAVE_SECONDS: a test run's "minute"
    int64_t autosave_tick_ms = 0;
    int64_t pictures_until_ms = 0; ///< a picture was asked for: the card again till then
    std::string autosave_blocked; ///< the timer's last "not now", logged once
    /// The autosaves asked for and not answered yet, in order: where and for what.
    struct PendingAutosave {
        Autosave::Reason reason;
        std::string path, dir, key;
        int keep = 3;
    };
    std::deque<PendingAutosave> autosaves_asked;
    uint64_t frames_seen = 0;
    int64_t frames_moved_ms = 0; ///< when the core last made a frame
    int states_pending = 0;      ///< save and load requests not answered yet
    bool undo_saved = false;     ///< the moment before the last load is in UndoPath
    bool undo_available = false;
    std::string undo_text;
    int load_slot = 0;     ///< the load under way: -1 an autosave, 0 the quick save, 1.. a slot
    int64_t load_time = 0; ///< its state's time
    /// Play waits for the quit's autosave (at most 5 s, as Azahar's quit waits for its own).
    std::string pending_play, pending_play_console;
    int64_t pending_play_until_ms = 0;

    State(VrShell* owner_, ShellOptions o)
        : owner{owner_}, opt{std::move(o)}, menu{*opt.settings, opt.px_per_dp} {
        // PSXR next-controls: Azahar's AZAHARFRAME_TEST_AUTOSAVE_SECONDS: a "minute" of Every,
        // the throttle and the first minute's grace is N seconds (test runs only).
        if (const char* s = std::getenv("PSXR_AUTOSAVE_SECONDS"); s && std::atoi(s) > 0) {
            autosave_unit_ms = static_cast<int64_t>(std::atoi(s)) * 1000;
            autosave.SetTimes(autosave_unit_ms, autosave_unit_ms);
            VR_LOG_INFO("autosave: test run: a minute is %d s", std::atoi(s));
        }
        SharedMenu::InstallHostRules();
        SharedMenu::SetGameKeyboardHost(true); // PSXR next-files: Azahar's VrShowing
        screen_grab.SetDirectory(opt.placement_dir); // PSXR display: screen-placement.txt
        // A change from the Qt pages (or the menu itself) is read on the next XR frame.
        store_subscription = opt.settings->Subscribe(
            {}, [this](const std::string&, const SettingValue&) { store_changed = true; });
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
        SharedMenu::SetGameKeyboardHost(false);
        opt.settings->Unsubscribe(display_subscription);
        opt.settings->Unsubscribe(store_subscription);
    }

    bool IsOpen() const {
        return menu.IsOpen() || in_window;
    }

    /// PSXR next-visuals: Azahar VR's Visuals::Where: no game, its in-game menu, the game.
    Vis::Where WhereNow() const {
        return !core ? Vis::Where::Home : IsOpen() ? Vis::Where::Menu : Vis::Where::Game;
    }

    /// Azahar VR's ShowToastText and HideToastText (hud.cpp): a newer text replaces the shown
    /// one; hiding takes it away only if it is still the one shown.
    void ShowToastText(const std::string& text) {
        owner->ShowToast(text);
    }
    void HideToastText(const std::string& text) {
        hud.Hide(text);
    }

    /// Azahar VR's MenuPanel::ApplyOptimize: the game's remembered level, Dynamic Resolution on and
    /// Internal Resolution, for this game in the menu's Per-Game scope or where the game has its own
    /// value already (a global one would change nothing for it), else global.
    void ApplyOptimize(const FrameXr::Optimize::Plan& plan) {
        const UI::SettingId resolution = UI::InternalResolutionRow(GameConsole());
        if (!core || !opt.settings || game.key.empty() || resolution == UI::SettingId::None) {
            return;
        }
        DynamicRes::SetGameLevel(plan.seed ? plan.factor : 0);
        const auto write = [&](UI::SettingId id, double value) {
            SettingValue own;
            const UI::SettingRow& row = UI::GetSettingRow(id);
            const std::string& key = row.key;
            // Dynamic Resolution is one value for every game (Azahar's PerGameSetting): a per-game
            // write of it would be dropped.
            const bool per_game = row.scope == UI::Scope::PerGame &&
                                  (menu.Scope() == 1 || opt.settings->Get(PerGameKey(key, game.key), &own));
            UI::WriteSetting(*opt.settings, id, value,
                             per_game ? UI::Scope::PerGame : UI::Scope::Global, game.key);
            VR_LOG_INFO("shell: Optimize: %s = %g (%s)", key.c_str(), value,
                        per_game ? "this game" : "global");
        };
        write(UI::SettingId::DynamicResolution, 1.0);
        write(resolution, plan.setting);
        const std::string toast = FrameXr::Optimize::ResultToast(plan, true);
        VR_LOG_INFO("shell: toast \"%s\"", toast.c_str());
        owner->ShowToast(toast, FrameXr::ToastTime::Long);
    }

    /// PSXR next-scale: Immersive runs for the game now (the setting, and the core says the game
    /// has it; the core's answer asked once a second).
    bool ImmersiveNow(int64_t now_ns) {
        if (!core || !opt.settings || !owner->three_d_caps) {
            return false;
        }
        if (world_caps_ns == 0 || now_ns - world_caps_ns >= 1'000'000'000) {
            world_caps = owner->three_d_caps();
            world_caps_ns = now_ns;
        }
        const bool on = ImmersiveModeOn(*opt.settings, game.key);
        return on && world_caps.immersive_ok &&
               (world_caps.world_scale || world_caps.immersive_window);
    }

    /// Azahar VR's grips on the immersive screen (immersive.cpp OnGameInput, the Full modes): the hand
    /// up and down moves the window, the stick is World Scale (forward, back: the screen's distance is
    /// it) and Screen Size (sideways), the D-pad the rest (ImmersivePad); then this frame's window and
    /// eased values for the core (vr/stereo/immersive_window.h, world_scale.h, lens_scale.h). A PS1 or
    /// PSP picture is drawn for the headset's whole view: World Scale and 3D Depth only. Returns the hand
    /// that holds it (-1: none): its grip, stick and the D-pad stay from the game.
    int ImmersiveFrame(const FrameInput& in, const Fx::InputFrame& input, bool head_valid,
                       const Fx::Posef& head, FrameOverlay* out) {
        namespace L = FrameXr::Immersive::Layout;
        namespace Names = FrameXr::Immersive::Names;
        const float dt = world_last_ns && in.now_ns > world_last_ns
                             ? static_cast<float>(in.now_ns - world_last_ns) * 1e-9f
                             : 0.0f;
        world_last_ns = in.now_ns;
        immersive_on = ImmersiveNow(in.now_ns);
        const bool enabled = in.have_input && head_valid && !IsOpen() &&
                             profile == UI::Profile::Frame && immersive_on;
        const bool game_on = opt.settings && core;
        const float setting = game_on ? WorldScale::Setting(*opt.settings, game.key)
                                      : Names::kWorldScaleAuto;
        // A game whose picture is a window of its own can place it; most of those can size it too.
        const bool placed = immersive_on && world_caps.immersive_window;
        const bool window = placed && world_caps.immersive_window_sizes;
        LensScale::Size lens = game_on ? LensScale::Setting(*opt.settings, game.key) : LensScale::Size{};
        if (!world_grabbed) {
            world_place = L::Placement{};
            world_place.size = lens.size;
            world_place.pitch_deg =
                game_on ? ImmersiveWindow::PitchSetting(*opt.settings, game.key) : L::kDefaultPitchDeg;
        }
        float world_ratio = 1.0f;
        const L::Adjuster::Result r =
            world_grip.Update(input, head, dt, enabled, world_place, &world_ratio);
        if (r.active && !world_grabbed) {
            grab_size = world_place.size;
            grab_pitch = world_place.pitch_deg;
            size_toast.Reset();
            world_live = setting; // the grab starts from the game's value
            world_toasted = -1;
            world_toast.Reset();
        }
        if (r.active && world_ratio != 1.0f && world_caps.world_scale) {
            world_live = Names::WorldScaleAfterGrip(world_live, world_ratio); // exact, not a stop
            world_toasted = Names::WorldScaleWhole(world_live);
        }
        // The toast follows the exact value at a readable rate (kWorldToastIntervalNs).
        if (r.active && world_toasted >= 0 &&
            world_toast.Due(Names::WorldScaleWhole(world_live), in.now_ns)) {
            ShowToastText(Names::WorldScaleToast(world_live));
        }
        if (window) {
            SizeFrame(in, r.active, &lens);
        }
        if (!r.active && world_grabbed) {
            // Let go (or the menu opened, Immersive stopped): the final value, to the game's own.
            if (world_toasted >= 0 && game_on) {
                if (world_toast.Due(Names::WorldScaleWhole(world_live), in.now_ns, true)) {
                    ShowToastText(Names::WorldScaleToast(world_live));
                }
                UI::WriteSetting(*opt.settings, UI::SettingId::WorldScale, world_live, OwnScope(), game.key);
                VR_LOG_INFO("shell: World Scale %.1f %% by the grip (%s)", world_live,
                            game.key.empty() ? "global" : "this game");
            }
            if (placed && game_on && std::abs(world_place.pitch_deg - grab_pitch) > 0.01f) {
                opt.settings->Set(OwnKey(Keys::kImmersivePitch), static_cast<double>(world_place.pitch_deg));
                VR_LOG_INFO("shell: the immersive screen %+.1f degrees up by the grip", world_place.pitch_deg);
            }
            world_live = -1.0f;
            world_toasted = -1;
        }
        world_grabbed = r.active;
        if (enabled && game_on) {
            ImmersivePad(in, input, r.active, window, placed, &lens);
        } else {
            scale_chord = {};
            scale_nudger.Reset();
            place_reset_ns = 0;
        }
        if (core) {
            WorldScale::Ease(world_live > 0.0f ? world_live : setting, in.now_ns);
            LensScale::Ease(lens, in.now_ns);
        }
        WindowFrame(in, placed, out);
        if (r.active) {
            place_hand = r.hand;
        } else if (place_hand >= 0 && (!enabled || place_reset_ns >= 0 ||
                                       input.hand[static_cast<size_t>(place_hand)].grip <= L::kGripRelease)) {
            place_hand = -1;
        }
        // The hand that put it back keeps its grip and the stick's click from the game until it lets
        // go. Latched, the D-pad stays from the game with either grip still down.
        return place_hand >= 0        ? place_hand
               : scale_chord.latched ? (scale_chord.down[1] ? 1 : 0)
                                     : -1;
    }

    /// Where a grip's change goes: the game's own value.
    UI::Scope OwnScope() const {
        return game.key.empty() ? UI::Scope::Global : UI::Scope::PerGame;
    }
    std::string OwnKey(const char* key) const {
        return game.key.empty() ? std::string(key) : UI::PerGameKey(key, game.key);
    }

    /// Azahar VR's fit (immersive.cpp OnFrame): the window's turn for the core's eyes, and 3D Depth's.
    void WindowFrame(const FrameInput& in, bool placed, FrameOverlay* out) {
        if (in.eyes_valid) {
            float half = 0.0f;
            const FrameXr::Immersive::Layout::ViewFov view = ImmersiveWindow::ViewOf(in.eyes, &half);
            if (view_settle.Add(view, half)) {
                VR_LOG_INFO("shell: Immersive: the middle of the view is %.1f degrees up",
                            FrameXr::Immersive::Layout::ViewMiddlePitch(view_settle.View()) *
                                FrameXr::Immersive::Layout::kRadToDeg);
            }
        }
        if (!immersive_on || !opt.settings || !core) {
            return;
        }
        if (placed && view_settle.Has()) {
            out->immersive.turn = ImmersiveWindow::Turn(view_settle.View(), world_place.pitch_deg,
                                                        ImmersiveWindow::OffsetSetting(*opt.settings));
            // The game's own lens, for Fill View: the picture's over what it was asked to be, once
            // both hold still and the lens isn't at its widest. Not under the menu, whose rows change
            // the one while the game waits.
            float now[2];
            const float lens = !IsOpen() && in.immersive_tan > 0.0f && in.immersive_tan < 1.55f && LensScale::Now(now)
                                   ? in.immersive_tan / now[0]
                                   : 0.0f;
            lens_held = lens > 0.0f && std::abs(lens - lens_last) < 1e-4f ? lens_held + 1 : 0;
            lens_last = lens;
            if (lens_held >= 30) {
                game_lens = lens;
            }
        }
        out->immersive.depth =
            static_cast<float>(ImmersiveWindow::DepthSetting(*opt.settings, game.key)) * 0.01f;
    }

    /// Azahar VR's Screen Size by the grip (immersive.cpp OnGameInput). `lens`: this frame's values.
    void SizeFrame(const FrameInput& in, bool held, LensScale::Size* lens) {
        namespace Names = FrameXr::Immersive::Names;
        const bool resized = std::abs(world_place.size / grab_size - 1.0f) > 0.005f;
        const auto toast = [&](bool last) {
            if (world_toasted < 0 &&
                size_toast.Due(Names::ScreenSizeWhole(world_place.size), in.now_ns, last)) {
                ShowToastText(Names::ScreenSizeToast(world_place.size, false, false));
            }
        };
        if (held) {
            lens->size = world_place.size;
            if (resized) {
                toast(false);
            }
        } else if (world_grabbed && resized) { // let go: to the game's own
            lens->size = world_place.size;
            opt.settings->Set(OwnKey(Keys::kImmersiveSize), static_cast<double>(world_place.size));
            toast(true);
            VR_LOG_INFO("shell: Screen Size %.0f %% by the grip", world_place.size * 100.0f);
        }
    }

    /// Azahar VR's D-pad and right stick's click while a grip holds the immersive screen (controls.cpp,
    /// immersive.cpp StepScale, NudgeOffset, StepDepth3d, OnResetPanels). Both grips: the scales. One:
    /// left and right the Immersive Offset, up and down 3D Depth (Azahar's with Scale Mode's Field of
    /// View, which is how a window grows here).
    void ImmersivePad(const FrameInput& in, const Fx::InputFrame& input, bool held, bool window,
                      bool placed, LensScale::Size* lens) {
        namespace L = FrameXr::Immersive::Layout;
        namespace Names = FrameXr::Immersive::Names;
        if (held && input.hand[1].stick_click) {
            if (place_reset_ns == 0) {
                place_reset_ns = in.now_ns;
            } else if (place_reset_ns > 0 && in.now_ns - place_reset_ns >= 1'000'000'000) {
                place_reset_ns = -1;
                ResetWindow(true);
                lens->size = world_place.size;
                recentre = true;
                ShowToastText("Position Reset");
                return;
            }
        } else if (place_reset_ns >= 0 || (!held && place_hand < 0)) {
            place_reset_ns = 0;
        }
        bool both = false;
        if (window) {
            const bool was = scale_chord.latched;
            both = scale_chord.Update(input.hand[0].grip, input.hand[1].grip, held);
            if (both != was) {
                VR_LOG_INFO("shell: both grips %s", both ? "down" : "up (both released)");
            }
        } else {
            scale_chord = {};
        }
        Fx::InputFrame pad = input; // the game's D-pad is PadFilter's to hold back
        const Fx::ScreenRig::DpadNudger::Steps step = scale_nudger.Filter(pad, both || held);
        if (!step.Any()) {
            return;
        }
        if (!both) {
            if (placed && step.right != 0) {
                const L::LensOffset before = ImmersiveWindow::OffsetSetting(*opt.settings);
                const L::LensOffset after = L::NudgedOffset(before, step.right, 0);
                ShowToastText(L::OffsetToast(after, true)); // also at the limit
                if (!(after == before)) {
                    ImmersiveWindow::WriteOffset(*opt.settings, after);
                }
                VR_LOG_INFO("shell: %s by the D-pad", L::OffsetToast(after, true).c_str());
            }
            if (world_caps.immersive_eyes && step.up != 0) {
                const int before = ImmersiveWindow::DepthSetting(*opt.settings, game.key);
                const int after = L::SteppedDepth(before, step.up);
                ShowToastText(Names::DepthToast(static_cast<unsigned>(after))); // also at the ends
                if (after != before) {
                    UI::WriteSetting(*opt.settings, UI::SettingId::ImmersiveDepth, after, OwnScope(), game.key);
                }
                VR_LOG_INFO("shell: %s by the D-pad", Names::DepthToast(static_cast<unsigned>(after)).c_str());
            }
            return;
        }
        if (!held) {
            ShowToastText(Names::kHoldScreenFirst);
            return;
        }
        int* const now[2] = {&lens->across, &lens->up};
        const int steps[2] = {step.right, step.up};
        const UI::SettingId ids[2] = {UI::SettingId::ImmersiveScaleX, UI::SettingId::ImmersiveScaleY};
        for (int i = 0; i < 2; i++) {
            if (steps[i] == 0) {
                continue;
            }
            const int after = L::SteppedScale(*now[i], steps[i]);
            if (after != *now[i]) {
                *now[i] = after;
                UI::WriteSetting(*opt.settings, ids[i], after, OwnScope(), game.key);
            }
            VR_LOG_INFO("shell: %s by the D-pad", L::ScaleToast(after, i == 1).c_str());
        }
        ShowToastText(steps[0] && steps[1] ? L::ScaleToasts(lens->across, lens->up)
                                           : L::ScaleToast(steps[1] ? lens->up : lens->across, steps[1] != 0));
    }

    /// Azahar VR's OnResetPanels: the window's height and size to their defaults, the game's saved ones
    /// gone. `grip`: the right stick's hold, which keeps the Immersive Offset; Reset Position puts that
    /// back too. The scales, 3D Depth and World Scale stay.
    void ResetWindow(bool grip) {
        namespace L = FrameXr::Immersive::Layout;
        if (!opt.settings) {
            return;
        }
        if (!grip && !(ImmersiveWindow::OffsetSetting(*opt.settings) == L::LensOffset{})) {
            ImmersiveWindow::WriteOffset(*opt.settings, {});
            VR_LOG_INFO("shell: the Immersive Offset starts over");
        }
        if (!core || !immersive_on || !world_caps.immersive_window) {
            return;
        }
        if (world_grabbed && world_toasted >= 0) { // the stick's World Scale stays
            UI::WriteSetting(*opt.settings, UI::SettingId::WorldScale, world_live, OwnScope(), game.key);
        }
        world_grip.Cancel();
        world_grabbed = false;
        world_live = -1.0f;
        world_toasted = -1;
        world_place = L::Placement{};
        for (const char* key : {Keys::kImmersivePitch, Keys::kImmersiveSize}) {
            if (game.key.empty()) {
                opt.settings->Set(key, key == Keys::kImmersiveSize ? Keys::kImmersiveSizeDefault
                                                                   : Keys::kImmersivePitchDefault);
            } else {
                opt.settings->Erase(OwnKey(key));
            }
        }
        VR_LOG_INFO("shell: the immersive screen starts over");
    }

    /// Azahar VR's Fill View (immersive.cpp FillView): once, the values stay the game's own.
    void FillView() {
        namespace L = FrameXr::Immersive::Layout;
        if (!opt.settings || !core || !immersive_on || !(game_lens > 0.0f) || !view_settle.Has()) {
            ShowToastText("Fill View: Close the Menu First"); // draft: no picture of Immersive's was shown yet
            return;
        }
        const L::Filled f =
            ImmersiveWindow::Fill(game_lens, view_settle.View(),
                                  ImmersiveWindow::PitchSetting(*opt.settings, game.key),
                                  LensScale::Setting(*opt.settings, game.key).up);
        opt.settings->Set(OwnKey(Keys::kImmersiveSize), static_cast<double>(f.size));
        UI::WriteSetting(*opt.settings, UI::SettingId::ImmersiveScaleX, f.scale_x, OwnScope(), game.key);
        const std::string toast = L::FillToast(f, false);
        VR_LOG_INFO("shell: %s, Screen Size %.0f %%, the game's lens %.3f", toast.c_str(), f.size * 100.0f,
                    game_lens);
        ShowToastText(toast);
    }

    /// Azahar VR's StepScreenCurve: grip + D-pad up or down while a grip holds the screen. The
    /// game's own curve when it has one, else the global one. Returns the toast.
    std::string StepScreenCurve(int dir) {
        if (!opt.settings) {
            return {};
        }
        const std::string game_key = core ? game.key : std::string();
        const std::string own = game_key.empty() ? std::string() : PerGameKey(Keys::kScreenCurve, game_key);
        SettingValue v;
        const bool per_game = !own.empty() && opt.settings->Get(own, &v);
        const std::string key = per_game ? own : Keys::kScreenCurve;
        const uint32_t before = static_cast<uint32_t>(std::max<int64_t>(
            0, opt.settings->GetInt(key, opt.settings->GetInt(Keys::kScreenCurve, Keys::kScreenCurveDefault))));
        const uint32_t after = FrameXr::Input::ScreenRig::StepCurve(before, dir);
        if (after != before) {
            opt.settings->Set(key, static_cast<int64_t>(after));
            VR_LOG_INFO("xr: screen curve %u degrees (%s)", after, per_game ? "this game's" : "global");
        }
        return FrameXr::Input::ScreenRig::CurveToast(after); // also at the ends, so the press shows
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
        const std::tm tm = Calendar::Local(now);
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
        analog_from = core ? core->PadAnalog() : -1; // the toast comes once the mode has changed
        Request(CoreCommand::Analog);
    }

    void ToggleFastForward() {
        if (!core) {
            VR_LOG_WARNING("shell: fast forward: no game runs");
            return;
        }
        // PSXR next-rows: Azahar's Fast Forward Speed (Settings, General).
        const int speed = static_cast<int>(
            opt.settings->GetInt(Keys::kFastForwardSpeed, Keys::kFastForwardSpeedDefault));
        core->SetFastForwardSpeed(speed);
        core->SetFastForward(!core->FastForward());
        VR_LOG_INFO("shell: fast forward %s (%d%%)", core->FastForward() ? "on" : "off", speed);
        // Azahar VR's SetFastForwardShown (app.cpp): the toast of the speed it is now.
        ShowToastText(core->FastForward() ? "Fast Forward" : "Normal Speed");
    }

    /// Close Game (and View held 1.5 s): the core unloads; the menu opens on the Games tab.
    void Stop() {
        if (!core) {
            VR_LOG_WARNING("shell: close game: no game runs");
            return;
        }
        user_stop = true;
        // PSXR next-controls: Azahar's quit autosave, asked before the unload: the core makes it
        // first.
        RequestAutosave(Autosave::Reason::Quit);
        Request(CoreCommand::Unload);
    }

    /// PSXR next-memory: Azahar's FrameMemoryEvent, its VR half (citra_qt.cpp): Level 1's toast
    /// (not over the menu), Level 2's question over the menu, which it opens: Turn Off Custom
    /// Textures (when they hold enough to matter), Resume, Stop Game. The game is paused while it
    /// shows, with Menu Pauses Game off too (its text says so). No Save State there: a state needs
    /// its memory more while it is written (the autosaves wait too: AutosaveGates).
    void MemoryFrame(const Fx::InputFrame& in) {
        namespace MW = FrameXr::MemWatch;
        std::deque<MemEvent> events;
        {
            std::scoped_lock lock{mem_mutex};
            events.swap(mem_events);
        }
        for (MemEvent& e : events) {
            if (!core) {
                continue; // only a game is paused or saved; the watch's log has the numbers
            }
            if (e.action == MW::Action::Warn) {
                if (mem_asking) {
                    continue;
                }
                const std::string text = MW::WarnText(e.used, e.max);
                if (IsOpen()) {
                    VR_LOG_INFO("memwarn: not shown over the menu: %s", text.c_str());
                    continue;
                }
                VR_LOG_INFO("memwarn: shown: %s", text.c_str());
                owner->ShowToast(text, FrameXr::ToastTime::Long);
                continue;
            }
            if (e.action != MW::Action::Pause || mem_asking) {
                continue;
            }
            const bool textures = e.textures_off && MW::TexturesMatter(e.texture_bytes, e.max);
            VR_LOG_INFO("memwarn: custom textures hold %llu MiB%s",
                        static_cast<unsigned long long>(e.texture_bytes >> 20),
                        textures ? "" : ": not worth turning off");
            const MW::PauseText t = MW::MakePauseText(e.used, e.max, textures);
            VR_LOG_WARNING("memwarn: paused: %s: %s", t.title.c_str(), t.body.c_str());
            mem_asking = true;
            mem_textures = textures;
            mem_textures_off = textures ? std::move(e.textures_off) : std::function<void()>{};
            std::function<void(int)> earlier;
            {
                std::scoped_lock lock{games_mutex};
                earlier = std::exchange(notice_answer,
                                        [this](int choice) { MemoryAnswer(choice, true); });
                notice = {};
                notice.kind = FrameXr::Menu::ModsDialogKind::Notice;
                notice.mod = t.title; // Notice: `mod` the title, `other` the body
                notice.other = t.body;
                notice.confirm = textures ? t.textures : t.resume;
                notice.cancel = textures ? t.resume : std::string{};
                notice.extra = t.stop;
                notice_new = true;
            }
            if (earlier) {
                earlier(0); // a new question answers the open one with no
            }
            mem_opened_menu = !IsOpen();
            if (!IsOpen()) {
                Open(in, true, Menu::Tab::Main);
            }
            ApplyPause();
            if (const char* env = std::getenv("PSXR_TEST_MEMWARN_ANSWER")) {
                const std::string a = env;
                const size_t colon = a.find(':');
                mem_test_answer = a.substr(0, colon);
                mem_test_at_ms =
                    SteadyMs() +
                    (colon == std::string::npos ? 0
                                                : static_cast<int64_t>(
                                                      std::atof(a.c_str() + colon + 1) * 1000));
            }
        }
        if (mem_asking && !mem_test_answer.empty() && SteadyMs() >= mem_test_at_ms) {
            const std::string a = std::exchange(mem_test_answer, {});
            VR_LOG_INFO("memwarn test: answered %s", a.c_str());
            // as the menu's buttons: confirm 1, cancel 0, extra 2
            const int choice = a == "stop"       ? 2
                               : a == "textures" ? (mem_textures ? 1 : 0)
                                                 : (mem_textures ? 0 : 1);
            std::function<void(int)> answer;
            {
                std::scoped_lock lock{games_mutex};
                answer = std::exchange(notice_answer, {});
                notice = {};
                notice_new = true;
            }
            if (answer) {
                answer(choice);
            }
        }
    }

    /// Azahar's FrameMemoryAnswer and FrameNoticeAnswer: Stop Game, Turn Off Custom Textures or
    /// Resume; then the menu closes (it opened for the question, or the answer was a yes) and the
    /// game goes on. `from_menu` false: the menu closed unanswered (Close), the question goes.
    void MemoryAnswer(int choice, bool from_menu) {
        if (!mem_asking) {
            return;
        }
        mem_asking = false;
        mem_test_answer.clear();
        const bool opened = std::exchange(mem_opened_menu, false);
        const bool textures = std::exchange(mem_textures, false);
        const std::function<void()> off = std::exchange(mem_textures_off, {});
        if (!from_menu) {
            std::scoped_lock lock{games_mutex};
            notice_answer = {};
            notice = {};
            notice_new = true;
        }
        if (choice == 2) {
            VR_LOG_INFO("memwarn: Stop Game");
            paused_by_menu = false; // the game goes: nothing to resume
            Stop();
            return;
        }
        if (choice == 1 && textures) {
            VR_LOG_INFO("memwarn: Turn Off Custom Textures");
            if (off) { // PsxrMemWarn's: the mods service, and the memory 2 s and 6 s after in the log
                off();
            }
        } else {
            VR_LOG_INFO("memwarn: Resume");
        }
        const bool was_paused = paused_by_menu;
        if (from_menu && IsOpen() && (opened || choice != 0)) {
            Close();
        } else {
            ApplyPause();
        }
        if (was_paused && !paused_by_menu) {
            VR_LOG_INFO("memwarn: the game goes on");
        }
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
        // The running game again (Mods' Restart): it may have been opened as a file, outside the
        // game folders.
        const bool again = !entry && core && !path.empty() && path == game.path;
        if ((!entry && !again) || !opt.play) {
            VR_LOG_WARNING("shell: play %s: %s", path.c_str(),
                           entry || again ? "the host starts no games" : "not in the list");
            return;
        }
        if (!std::filesystem::exists(path)) {
            VR_LOG_WARNING("shell: play %s: the file isn't there", path.c_str());
            return;
        }
        const char* console = entry ? Common::GameSystemName(entry->system)
                              : GameConsole() == UI::Console::PS1 ? "PS1"
                              : GameConsole() == UI::Console::PSP ? "PSP"
                                                                  : "PS2";
        VR_LOG_INFO("shell: play %s (%s)", path.c_str(), console);
        playing_next = true;
        Close();
        // PSXR next-controls: the running game's quit autosave first; the next game starts once
        // it is made (ContinuePlay), as Azahar's quit waits for its own.
        if (core && RequestAutosave(Autosave::Reason::Quit)) {
            pending_play = path;
            pending_play_console = console;
            pending_play_until_ms = SteadyMs() + 5000;
            return;
        }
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

    /// Menu then L3 (Quest, XR Elite): the left stick is the D-Pad or the stick, kept for the game
    /// (Azahar VR's D-pad mode, controls.cpp SaveDpadMode).
    void ToggleLeftStick() {
        if (!core || !opt.settings) {
            return;
        }
        const In::PadConfig c = PadConfigFor();
        const In::LeftStickMode mode = In::OtherLeftStick(c.left_stick, c.game_pad_digital);
        UI::WriteSetting(*opt.settings, UI::SettingId::LeftStick,
                         mode == In::LeftStickMode::Stick  ? Keys::kLeftStickStick
                         : mode == In::LeftStickMode::DPad ? Keys::kLeftStickDPad
                                                           : Keys::kLeftStickAuto,
                         OwnScope(), game.key);
        ConfigPads();
        const bool dpad = In::LeftStickIsDPad(mode, c.game_pad_digital);
        VR_LOG_INFO("shell: Left Stick: %s (pad)", dpad ? "D-Pad" : "Stick");
        ShowToastText(dpad ? "Left Stick: D-Pad" : "Left Stick: Stick");
    }

    /// The filters' configs again: the headset's now, the gamepads' at the next frame.
    void ConfigPads() {
        filter.SetConfig(PadConfigFor());
        gamepads.Refresh();
    }

    /// A gamepad has the Frame's buttons whatever headset is worn (docs/CONTROLS.md).
    In::GamepadSettings GamepadSettingsFor(const In::GamepadState& gamepad) const {
        In::GamepadSettings g;
        g.pad = PadConfigFor();
        if (g.pad.profile != In::Profile::Frame) {
            g.pad.left_stick = In::LeftStickMode::Auto; // Quest's row: a gamepad has a D-Pad
        }
        g.pad.profile = In::Profile::Gamepad;
        g.pad.game_pad_digital = false;
        const std::string key = In::GamepadKey(gamepad);
        g.pad.bindings =
            In::ReadGamepadBindings(*opt.settings, key, In::FamilyOf(g.pad.console), game.key).bindings;
        g.open_menu = (*g.pad.bindings)[In::PadTarget::OpenMenu];
        g.use = In::GetUseGamepad(*opt.settings, key);
        return g;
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
        // The Frame has a D-Pad: its left stick stays the stick.
        c.game_pad_digital = pad_digital && profile != UI::Profile::Frame;
        c.bindings = Controls::CurrentBindings(*opt.settings, profile, console, game.key);
        return c;
    }

    std::string StatePath(const std::string& what) const {
        return game.states_dir + "/" + game.key + "." + what + ".state";
    }

    // ---- PSXR next-controls: Azahar VR's autosave (citra_qt.cpp FrameAutosave*) ----

    struct AutosaveValues {
        bool on = false;
        int every = Keys::kAutosaveEveryDefault;
        int keep = Keys::kAutosaveKeepDefault;
    };

    /// The running game's values (its own, else the global ones).
    AutosaveValues AutosaveNow() const {
        const UI::SettingValues v = UI::ReadSettings(*opt.settings, game.key);
        const auto value = [&](UI::SettingId id) {
            return static_cast<int>(std::lround(v.game[static_cast<size_t>(id)]));
        };
        AutosaveValues a;
        a.on = value(UI::SettingId::Autosave) != 0;
        a.every = Autosave::ClampEvery(value(UI::SettingId::AutosaveEvery));
        a.keep = Autosave::ClampKeep(value(UI::SettingId::AutosaveKeep));
        return a;
    }

    Autosave::Gates AutosaveGates() const {
        Autosave::Gates g;
        g.game = core && core->Running() && !game.key.empty();
        g.paused = g.game && core->Paused();
        g.playing = g.game && !g.paused;
        g.frames_recent = g.game && SteadyMs() - frames_moved_ms < 1000;
        g.loading_state = states_pending > 0;
        g.memory_low = MemWarn::Critical(); // PSXR next-memory: Azahar's FrameAutosaveGates
        return g;
    }

    std::string UndoPath() const {
        return StatePath("undo");
    }

    /// Azahar's FrameRequestAutosave: the state, then its picture, asked of the core in that
    /// order (and before anything asked after: the menu's pause, the quit's unload).
    bool RequestAutosave(Autosave::Reason reason) {
        if (!core || game.key.empty()) {
            return false;
        }
        const AutosaveValues a = AutosaveNow();
        if (!a.on) {
            return false;
        }
        const int64_t now = SteadyMs();
        const std::string why = autosave.Blocked(reason, now, AutosaveGates());
        if (!why.empty()) {
            // The timer asks every second while it is due: each reason once in the log.
            const std::string line = std::string(Autosave::ReasonName(reason)) + ": not now: " + why;
            if (reason != Autosave::Reason::Timer || line != autosave_blocked) {
                VR_LOG_INFO("autosave: %s", line.c_str());
            }
            autosave_blocked = line;
            return false;
        }
        autosave_blocked.clear();
        const std::string dir = Autosave::Dir(game.states_dir);
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const std::string path =
            reason == Autosave::Reason::MenuOpen
                ? Autosave::MenuPathFor(dir, game.key)
                : Autosave::PathFor(dir, game.key, static_cast<int64_t>(std::time(nullptr)));
        VR_LOG_INFO("autosave: %s: asked for (%s)", Autosave::ReasonName(reason), path.c_str());
        autosaves_asked.push_back({reason, path, dir, game.key, a.keep});
        Request(CoreCommand::SaveState, path, false, TagOf(reason));
        Request(CoreCommand::Thumbnail, Autosave::ThumbPathFor(path), false, kTagThumb);
        autosave.Fired(now);
        return true;
    }

    /// About once a second (Azahar's FrameAutosaveTick): the play time, then the timer's.
    void AutosaveTick() {
        const int64_t now = SteadyMs();
        if (now - autosave_tick_ms < 1000) {
            return;
        }
        autosave_tick_ms = now;
        if (!pending_play.empty() && now > pending_play_until_ms) {
            VR_LOG_WARNING("autosave: quit: no answer in 5 s; the next game starts");
            ContinuePlay();
        }
        if (!core || game.key.empty()) {
            return;
        }
        const Autosave::Gates g = AutosaveGates();
        autosave.Tick(now, g.playing && g.frames_recent);
        const AutosaveValues a = AutosaveNow();
        if (a.on && autosave.Due(a.every * autosave_unit_ms)) {
            RequestAutosave(Autosave::Reason::Timer);
        }
        // The card again while the menu shows it ("3 Minutes Ago" moves on) or a picture is on
        // its way: the reader takes a file once it has stopped changing, and PCSX2 writes its
        // picture a second or two after it answers.
        if (IsOpen() || now < pictures_until_ms) {
            FillAutosaves();
        }
    }

    /// Azahar's FramePushAutosaves: Load State's card (the menu-open autosave and Keep of the
    /// rest, newest first) and Undo Load's text.
    void FillAutosaves() {
        host.autosaves.clear();
        host.undo_load.clear();
        if (!core || game.key.empty()) {
            return;
        }
        const AutosaveValues a = AutosaveNow();
        const int64_t now = static_cast<int64_t>(std::time(nullptr));
        for (const Autosave::Entry& e :
             Autosave::Shown(Autosave::List(Autosave::Dir(game.states_dir), game.key), a.keep)) {
            Menu::AutosaveCard c;
            c.ago = Autosave::AgoLocal(e.time, now);
            c.time = Autosave::LocalDateTime(e.time);
            c.clock = Autosave::LocalTime(e.time);
            c.id = Autosave::EntryId(e);
            if (!e.thumb.empty()) {
                c.picture = thumbs.Get(e.thumb);
            }
            host.autosaves.push_back(std::move(c));
        }
        host.undo_load = undo_available ? undo_text : std::string();
    }

    /// Azahar's advfix: a load first saves the moment before to Undo Load's file; once loaded,
    /// Undo Load is offered ("Slot 3 Loaded: 10:22"). `slot`: -1 an autosave, 0 the quick save.
    void LoadWithUndo(const std::string& path, int slot, int64_t time, bool quick) {
        if (!core || game.key.empty()) {
            VR_LOG_WARNING("shell: load state: no game runs");
            return;
        }
        if (HardcoreRefuses()) {
            return;
        }
        undo_saved = false;
        load_slot = slot;
        load_time = time;
        Request(CoreCommand::SaveState, UndoPath(), false, kTagUndoSave);
        Request(CoreCommand::LoadState, path, quick, kTagLoad);
    }

    /// PSXR achievements: no state is loaded in Hardcore Mode, from the menu or by a shortcut.
    bool HardcoreRefuses() {
        if (!Achievements::HardcoreActive()) {
            return false;
        }
        VR_LOG_INFO("shell: load state: refused, Hardcore Mode is on");
        ShowToastText(Achievements::Words::kRefused);
        return true;
    }

    void UndoLoad() {
        if (!undo_available || !core || HardcoreRefuses()) {
            return;
        }
        VR_LOG_INFO("autosave: Undo Load");
        undo_available = false;
        undo_text.clear();
        Request(CoreCommand::LoadState, UndoPath(), false, kTagUndoLoad);
        FillAutosaves();
    }

    /// Load State's card: the autosave the card showed (its file and time), found again now;
    /// one gone or replaced since is not loaded (Azahar's notice, here its title as a toast).
    void LoadAutosave(const std::string& id) {
        if (!core || game.key.empty()) {
            return;
        }
        const std::vector<Autosave::Entry> all =
            Autosave::List(Autosave::Dir(game.states_dir), game.key);
        const int i = Autosave::FindEntry(all, id);
        if (i < 0) {
            VR_LOG_WARNING("autosave: %s is gone or changed since it was shown: not loaded",
                           id.c_str());
            ShowToastText("This Save State Couldn't Be Loaded");
            return;
        }
        const Autosave::Entry& e = all[static_cast<size_t>(i)];
        VR_LOG_INFO("autosave: load %s", e.path.c_str());
        Close();
        LoadWithUndo(e.path, -1, e.time, false);
    }

    /// A state request's answer (Azahar's FrameAutosaveWritten, FrameUndoOffered).
    void StateDone(const VrShell::DoneResult& d) {
        const CoreCommandResult& r = d.result;
        if (r.command == CoreCommand::SaveState || r.command == CoreCommand::LoadState) {
            states_pending = std::max(0, states_pending - 1);
        }
        switch (d.tag) {
        case kTagTimer:
        case kTagMenuOpen:
        case kTagQuit: {
            if (autosaves_asked.empty()) {
                break;
            }
            const PendingAutosave p = autosaves_asked.front();
            autosaves_asked.pop_front();
            const char* name = Autosave::ReasonName(p.reason);
            if (!r.ok || !std::filesystem::exists(p.path)) {
                VR_LOG_WARNING("autosave: %s: failed (%s)", name, r.detail.c_str());
                const std::string toast = autosave_failures.Show(SteadyMs());
                if (!toast.empty() && core) {
                    VR_LOG_INFO("autosave: toast \"%s\"", toast.c_str());
                    ShowToastText(toast);
                }
            } else {
                VR_LOG_INFO("autosave: %s: written %s", name, p.path.c_str());
                // The menu-open one is not counted in Keep, and its write prunes nothing.
                if (p.reason != Autosave::Reason::MenuOpen) {
                    if (const size_t n = Autosave::Prune(p.dir, p.key, p.keep)) {
                        VR_LOG_INFO("autosave: %zu old ones deleted (Keep %d)", n, p.keep);
                    }
                }
                // The timer's only (the menu's and the quit's say nothing): Azahar's "Autosaved"
                // label over the screen's corner, its toast where there is no label.
                if (p.reason == Autosave::Reason::Timer && !IsOpen()) {
                    VR_LOG_INFO("autosave: toast \"Autosaved\"");
                    ShowToastText("Autosaved");
                }
            }
            if (p.reason == Autosave::Reason::Quit) {
                ContinuePlay();
            }
            FillAutosaves();
            break;
        }
        case kTagUndoSave:
            undo_saved = r.ok && std::filesystem::exists(UndoPath());
            break;
        case kTagLoad:
            if (r.ok && undo_saved) {
                undo_available = true;
                undo_text = Autosave::UndoText(load_slot, load_time);
                VR_LOG_INFO("autosave: Undo Load offered (\"%s\")", undo_text.c_str());
                FillAutosaves();
            }
            break;
        case kTagThumb:
            if (r.ok && r.views > 1) {
                thumbs.Views(d.path, r.views);
            }
            pictures_until_ms = SteadyMs() + 5000;
            FillAutosaves();
            break;
        default:
            break;
        }
    }

    /// Play after the quit's autosave (or its 5 s).
    void ContinuePlay() {
        if (pending_play.empty()) {
            return;
        }
        const std::string path = std::exchange(pending_play, {});
        const std::string console = std::exchange(pending_play_console, {});
        opt.play(path, console);
        if (core) {
            Request(CoreCommand::Unload);
        }
    }

    /// Whether the game is 2D or 3D, for the rows: the core finds out while it runs, and Game Type
    /// changes it with the menu open.
    void FillGame3D() {
        host.three_d = owner->three_d_caps ? owner->three_d_caps() : ThreeDCaps{};
        const bool playing = core != nullptr && !game.key.empty();
        const auto layers = Diorama::CurrentCoreState();
        host.layers_ok = playing && layers == Diorama::CoreLayersState::Is2D;
        host.game_3d = playing && layers == Diorama::CoreLayersState::Has3D;
        game_3d_ms = SteadyMs();
    }

    /// What the menu shows of the game (Azahar's SetInGameMenuInfo): its key, console, saves,
    /// the games; the core's 3D asked when `ask_caps` (the menu opens, the console is known).
    void FillHost(bool ask_caps) {
        const bool playing = core != nullptr && !game.key.empty();
        host.game = playing ? game.key : std::string();
        host.title = playing ? game.title : std::string();
        host.console = GameConsole();
        host.profile = profile;
        host.can_flat = static_cast<bool>(opt.switch_to_flat); // PSXR desktop
        host.can_window = static_cast<bool>(opt.show_window) && WindowPanel::Enabled(); // PSXR display
        host.passthrough_ok = passthrough_ok;                   // PSXR android
        host.gaze_available = EyeConvergence::Offered();
        host.cpu_narrowed = Common::CpuAffinity::Narrowed();    // PSXR next-picture
        host.bfi_uneven_hz = FrameXr::MotionClarity::UnevenHz(display_period_ns);
        if (ask_caps) {
            FillGame3D();
        }
        host.quick_save = playing && std::filesystem::exists(StatePath("quick"));
        for (int i = 0; i < SharedMenu::kSlots; i++) {
            host.slots[static_cast<size_t>(i)] =
                playing ? When(StatePath("slot" + std::to_string(i + 1))) : std::string();
        }
        host.games = CurrentGames();
        host.running = playing ? game.path : std::string();
        // PSXR next-rows: what the device and the core can do, for PSXR's locks.
        host.can_curve = can_curve;
        host.can_foveate = Foveation::DeviceCanFoveate();
        const auto layers = Diorama::CurrentCoreState();
        host.layers_ok = playing && layers == Diorama::CoreLayersState::Is2D;
        host.game_3d = playing && layers == Diorama::CoreLayersState::Has3D;
        host.lossless_dll = FrameGen::LosslessDllFound();
        host.refresh_rates = RefreshRate::g_offered.load(std::memory_order_relaxed);
        host.android = Platform::kAndroid;
        host.pad_mode_locked = playing && core->PadModeLocked(); // PSXR next-rows: Analog
        host.hardcore = playing && Achievements::HardcoreActive(); // PSXR achievements
        FillAutosaves(); // PSXR next-controls: Load State's card
    }

    /// PSXR next-rows: Azahar's 17 stats (stats_source.h) from the core, the session and the
    /// settings the game runs with.
    void FillStats() {
        SharedMenu::StatsNumbers n;
        const bool playing = core != nullptr && !game.key.empty();
        if (playing) {
            n.game = core->LastSecond();
            n.factor = g_drawn_scale.load(std::memory_order_relaxed);
            const UI::SettingValues v = UI::ReadSettings(*opt.settings, game.key);
            n.super_res = static_cast<uint32_t>(
                std::lround(v.game[static_cast<size_t>(UI::SettingId::SuperResolution)]));
            n.frame_gen_mode = static_cast<uint32_t>(
                std::lround(v.game[static_cast<size_t>(UI::SettingId::FrameGen)]));
            n.frame_gen_state = static_cast<uint8_t>(FrameGen::GetFrameGenState());
            const FrameGen::FrameGenLiveStats fg = FrameGen::GetFrameGenLiveStats();
            n.frame_gen_generated_fps = fg.generated_fps;
            n.frame_gen_total_fps = fg.total_fps;
        }
        n.display_hz = display_hz;
        n.late_frames = late_frames;
        n.gpu_busy_pct = DynamicRes::GpuBusyPct(); // PSXR next-scale: Azahar's GPU stat
        host.stats = playing ? stats_source.Rows(n) : SharedMenu::StatsGroups{};
        static const bool log = std::getenv("PSXR_MENU_PLACES") != nullptr;
        if (log && playing) {
            VR_LOG_INFO("shell: stats: %s", SharedMenu::StatsLine(host.stats).c_str());
        }
    }

    /// Azahar VR's quick save (citra_qt's g_frame_xr_quick_save): "Quick Saved" once it is
    /// there (Done).
    void QuickSave() {
        Request(CoreCommand::SaveState, StatePath("quick"), true);
    }

    /// Azahar VR's quick load: "No Quick Save" without one, else "Quick Loaded" once loaded.
    void QuickLoad() {
        if (!core || game.key.empty()) {
            VR_LOG_WARNING("shell: quick load: no game runs");
            return;
        }
        if (HardcoreRefuses()) {
            return;
        }
        if (!std::filesystem::exists(StatePath("quick"))) {
            VR_LOG_INFO("shell: quick load: no quick save");
            ShowToastText("No Quick Save");
            return;
        }
        // PSXR next-controls: Azahar's Undo Load ("Quick Save Loaded: 10:22")
        LoadWithUndo(StatePath("quick"), 0, Autosave::FileTime(StatePath("quick")), true);
    }

    void Request(CoreCommand command, const std::string& path = {}, bool quick = false,
                 int tag = kTagNone) {
        if (!core) {
            VR_LOG_WARNING("shell: %s: no game runs", CommandName(command));
            return;
        }
        if (command == CoreCommand::SaveState || command == CoreCommand::LoadState) {
            states_pending++; // PSXR next-controls: no autosave while one is under way
        }
        if (!path.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(game.states_dir, ec);
        }
        VR_LOG_INFO("shell: %s%s%s", CommandName(command), path.empty() ? "" : " ", path.c_str());
        VrShell* shell = owner;
        core->Request(command, path, [shell, quick, tag, path](const CoreCommandResult& r) {
            std::scoped_lock lock{shell->done_mutex};
            shell->done.push_back({r, quick, tag, path});
        });
    }

    bool PausesGame() const {
        return opt.settings->GetBool(Keys::kMenuPausesGame, Keys::kMenuPausesGameDefault);
    }

    /// Menu Pauses Game: paused while open, and only resumed if the menu paused it.
    void ApplyPause() {
        // PSXR next-memory: and while the memory question shows ("The game is paused so ...")
        const bool want = IsOpen() && (PausesGame() || mem_asking);
        if (want && !paused_by_menu && core && core->Running() && !core->Paused()) {
            paused_by_menu = true;
            Request(CoreCommand::Pause);
        } else if (!want && paused_by_menu) {
            paused_by_menu = false;
            Request(CoreCommand::Resume);
        }
    }

    /// Azahar VR's VrUi::OpenMenu (controls.cpp): in front of the head, level, facing it, on
    /// `tab`; Menu and View held from opening must be let go before they act again.
    void Open(const Fx::InputFrame& in, bool have_input, Menu::Tab tab) {
        FillHost(true);
        Fx::Vec3f head{0.0f, 0.0f, 0.0f};
        Fx::Vec3f ahead{0.0f, 0.0f, -1.0f};
        if (have_input && in.head_active) {
            head = in.head.position;
            const Fx::Vec3f f = Fx::Rotate(in.head.orientation, {0.0f, 0.0f, -1.0f});
            if (std::hypot(f.x, f.z) > 0.1f) {
                ahead = Fx::Normalized(Fx::Vec3f{f.x, 0.0f, f.z});
            }
        }
        const Fx::Vec3f at = head + ahead * kMenuDistance;
        menu.Open({Fx::FaceViewer(at, head, {0.0f, 1.0f, 0.0f}), at}, kPanelWidth, tab);
        // PSXR display: Azahar's EnterMenu: the window goes where the menu is, for its tile.
        in_window = false;
        WindowPanel::Hide();
        WindowPanel::ClearMenuWindow();
        WindowPanel::PlaceForMenu(in, kMenuDistance);
        if (opt.menu_open_changed) {
            opt.menu_open_changed(true);
        }
        menu_hold = {}; // Menu is still held from opening: a new hold closes the menu
        view_hold = {};
        grab.Reset();
        fresh = true;
        VR_LOG_INFO("shell: menu opened (%s controllers)",
                    profile == UI::Profile::Frame ? "Frame" : "Quest");
        // PSXR next-controls: Azahar's menu-open autosave, asked before the menu's pause
        RequestAutosave(Autosave::Reason::MenuOpen);
        ApplyPause();
    }

    void Close() {
        if (!IsOpen()) {
            return;
        }
        SharedMenu::CancelMenuKeyboard(); // Azahar's LeaveMenu: a keyboard over the menu goes too
        swkbd_shown = false;
        menu.Close();
        // PSXR display: Azahar's LeaveMenu and SetInGameMenu(false): the window back home, the
        // next menu opens on the tab menu.
        in_window = false;
        WindowPanel::Hide();
        WindowPanel::ClearMenuWindow();
        WindowPanel::Restore();
        VR_LOG_INFO("shell: menu closed");
        if (opt.menu_open_changed) {
            opt.menu_open_changed(false);
        }
        if (mem_asking) {
            MemoryAnswer(0, false); // Azahar's: the menu closed unanswered resumes
        }
        ApplyPause();
    }

    /// What a click in the menu does (Azahar's GMainWindow::FrameMenuRequest for PSXR): Quick
    /// Save, Quick Load, a slot, Screenshot and Restart close the menu first, as Azahar's.
    void Handle(const std::vector<SharedMenu::Event>& events) {
        using SharedMenu::Action;
        for (const SharedMenu::Event& e : events) {
            switch (e.action) {
            case Action::Continue:
                Close();
                break;
            case Action::QuickSave:
                Close();
                QuickSave();
                break;
            case Action::QuickLoad:
                Close();
                QuickLoad();
                break;
            case Action::SaveSlot:
                Close();
                Request(CoreCommand::SaveState, StatePath("slot" + std::to_string(e.index)));
                break;
            case Action::LoadSlot: {
                Close();
                const std::string slot = StatePath("slot" + std::to_string(e.index));
                LoadWithUndo(slot, e.index, Autosave::FileTime(slot), false); // PSXR next-controls
                break;
            }
            case Action::LoadAutosave: // PSXR next-controls: Load State's Autosave card
                LoadAutosave(e.path);
                break;
            case Action::UndoLoad:
                Close();
                UndoLoad();
                break;
            case Action::Restart:
                Close();
                Request(CoreCommand::Reset);
                break;
            case Action::Screenshot:
                Close();
                Screenshot();
                break;
            case Action::CloseGame:
                Stop();
                break;
            case Action::PlayGame:
                Play(e.path);
                break;
            case Action::Optimize: // Azahar's: from the next second of play
                VR_LOG_INFO("shell: Optimize");
                Close();
                FrameXr::Optimize::Ask();
                break;
            case Action::ConsoleButton: // Settings, Console: the DualShock's Analog (PS2)
                VR_LOG_INFO("shell: Analog");
                Analog();
                break;
            case Action::ResetPosition: // Azahar's Reset Position: as View + Right Stick Click
                VR_LOG_INFO("shell: Reset Position");
                recentre = true;
                ResetWindow(false);
                break;
            case Action::FillView:
                FillView();
                break;
            case Action::Window: // PSXR display: Azahar's window in the in-game menu
                VR_LOG_INFO("shell: PSXR's Window");
                if (opt.show_window) {
                    opt.show_window();
                }
                break;
            case Action::About: // PSXR next-picture: Azahar's About, in PSXR's Window
                VR_LOG_INFO("shell: About");
                if (opt.show_about) {
                    opt.show_about();
                }
                break;
            case Action::MoreSettings: // Azahar's, in PSXR's Window
                VR_LOG_INFO("shell: More Settings");
                if (opt.show_settings) {
                    opt.show_settings();
                }
                break;
            case Action::SwitchToFlat: // PSXR desktop
                VR_LOG_INFO("shell: Switch to Flat");
                Close();
                if (opt.switch_to_flat) {
                    opt.switch_to_flat();
                }
                break;
            case Action::FavouriteGame: // PSXR covers: Azahar's FrameGames, on the feed's thread
                Covers::ToggleFavourite(e.path);
                break;
            case Action::GameCover:
                // PSXR next-files: Use My Own Image: Qt's image dialog in PSXR's Window (Azahar's
                // FrameCoverCommand), the rest on the feed's thread
                if (static_cast<Covers::CoverAction>(e.index) == Covers::CoverAction::Own &&
                    opt.own_image) {
                    VR_LOG_INFO("shell: Use My Own Image for %s", e.path.c_str());
                    opt.own_image(e.path);
                    break;
                }
                Covers::ChooseCover(e.path, static_cast<Covers::CoverAction>(e.index));
                break;
            case Action::AddGameFolder: // PSXR next-files: Azahar's AddGameFolder
                VR_LOG_INFO("shell: Add Folder");
                if (opt.add_game_folder) {
                    opt.add_game_folder();
                }
                break;
            case Action::DownloadThumbnails: {
                std::vector<std::string> paths;
                std::size_t at = 0;
                for (std::size_t nl; (nl = e.path.find('\n', at)) != std::string::npos; at = nl + 1) {
                    if (nl > at) {
                        paths.push_back(e.path.substr(at, nl - at));
                    }
                }
                Covers::DownloadThumbnails(paths);
                break;
            }
            case Action::NoticeAnswer: {
                std::function<void(int)> answer;
                {
                    std::scoped_lock lock{games_mutex};
                    answer = std::exchange(notice_answer, {});
                    notice = {};
                    notice_new = true;
                }
                VR_LOG_INFO("shell: the question: %s",
                            e.index == 2 ? "extra" : e.index ? "yes" : "no");
                if (answer) {
                    answer(e.index);
                }
                break;
            }
            case Action::SettingChanged:
                VR_LOG_INFO("shell: setting %s changed", UI::GetSettingRow(e.setting).key.c_str());
                if (e.setting == UI::SettingId::MenuPausesGame) {
                    ApplyPause();
                }
                // PSXR next-scale: Azahar's toast for World Scale's slider (menu_panel.cpp): the
                // value the row wrote (the game's own in Per-Game, else the global one)
                if (e.setting == UI::SettingId::WorldScale) {
                    const UI::SettingValues v =
                        UI::ReadSettings(*opt.settings, core ? game.key : std::string());
                    const size_t i = static_cast<size_t>(UI::SettingId::WorldScale);
                    ShowToastText(FrameXr::Immersive::Names::WorldScaleToast(
                        static_cast<float>(e.index == 1 ? v.game[i] : v.global[i])));
                }
                // PSXR next-picture: Azahar's toast when Black Frame Insertion is turned on
                if (e.setting == UI::SettingId::MotionClarityNormal &&
                    UI::ReadSettings(*opt.settings, core ? game.key : std::string())
                            .game[static_cast<size_t>(UI::SettingId::MotionClarityNormal)] != 0) {
                    ShowToastText(FrameXr::Immersive::Names::kMotionClarityImmersiveToast);
                }
                // PSXR next-controls: Azahar's Saves rows. In Per-Game the switch is this game's
                // only: say so. Keep lowered: this game's oldest go at once.
                if (e.setting == UI::SettingId::Autosave && e.index == 1) {
                    const std::string toast = Autosave::ScopeToast(AutosaveNow().on, game.title);
                    VR_LOG_INFO("autosave: toast \"%s\"", toast.c_str());
                    ShowToastText(toast);
                }
                if (e.setting == UI::SettingId::AutosaveKeep && core && !game.key.empty()) {
                    const int keep = AutosaveNow().keep;
                    if (const size_t n =
                            Autosave::Prune(Autosave::Dir(game.states_dir), game.key, keep)) {
                        VR_LOG_INFO("autosave: %zu old ones deleted (Keep %d)", n, keep);
                    }
                }
                if (e.setting == UI::SettingId::Autosave ||
                    e.setting == UI::SettingId::AutosaveKeep) {
                    FillAutosaves();
                }
                // 3D Depth, 3D Conversion, HUD Depth, Convergence: the stereo screen reads the
                // store every frame.
                break;
            }
        }
    }

    /// Azahar VR's MenuFrame (controls.cpp) for the holds, then the panel (MenuPanel::Frame).
    void MenuFrame(const FrameInput& fin, const Fx::InputFrame& in, FrameOverlay* out) {
        if (fin.have_input) {
            const bool menu_down = in.menu || menu_pad.menu;
            const bool view_down = in.view || menu_pad.view;
            if (menu_down && (in.hand[0].bumper || in.hand[1].bumper || menu_pad.prev_tab ||
                              menu_pad.next_tab || view_down || menu.Listening())) {
                // A chord being formed (VR / flat), or Menu given to an Edit Controls chip: no
                // close; a new Menu press starts a new hold.
                menu_hold.armed = false;
                menu_hold.down = false;
            }
            if (menu_hold.Update(menu_down, fin.now_ns, kMenuHoldNs)) {
                VR_LOG_INFO("shell: Menu held, closing the in-game menu");
                Close();
                return;
            }
            if (view_hold.Update(view_down, fin.now_ns, kStopHoldNs)) {
                VR_LOG_INFO("shell: View held, stopping the game");
                Stop();
            }
        }
        // PSXR display: Azahar's MenuFrame: PSXR's window when it is asked for (the tile, or a
        // dialog over the game), else the menu; back from the window, the menu as it was
        // (MenuPanel::Resume: Open keeps the tab, buttons held from the window click nothing).
        const bool window = WindowPanel::Enabled() && WindowPanel::MenuWindow();
        if (window && !in_window) {
            in_window = true;
            menu.Close();
            VR_LOG_INFO("shell: in-game menu: PSXR's window");
        } else if (!window && in_window) {
            in_window = false;
            WindowPanel::Hide();
            menu.Open(menu.Pose(), menu.Width(), menu.View().tab);
            VR_LOG_INFO("shell: in-game menu: the tab menu again");
        }
        if (in_window) {
            out->quads = {};
            Window(fin, in, out);
            return;
        }
        if (fin.have_input) {
            // A Frame grip moves the menu (Azahar VR's MoveMenuByGrip).
            if (profile == UI::Profile::Frame) {
                if (const auto moved =
                        grab.Update(in, {menu.Pose(), menu.Width(), menu.Height(), true, 0.0f})) {
                    menu.Move(*moved);
                }
            }
        }
        // PSXR next-files: Azahar's game keyboard over the menu (controls.cpp EnterSwkbd,
        // SwkbdFrame, LeaveSwkbd): asked for by the menu (Search, Add Cheat), it shows on the
        // menu's image in the menu's place until a button answers; then the menu as it was
        // (Resume: what is held from the keyboard clicks nothing).
        const bool want_swkbd = swkbd.Poll() && SharedMenu::GameKeyboardOverMenu();
        if (want_swkbd && !swkbd_shown) {
            swkbd.Place(menu.Pose(), menu.Width());
            swkbd_shown = true;
            fresh = true; // the menu's picture is out of date until the keyboard's is in
            VR_LOG_INFO("shell: game keyboard shown over the menu");
        } else if (!want_swkbd && swkbd_shown) {
            swkbd_shown = false;
            menu.Resume();
            fresh = true;
            VR_LOG_INFO("shell: game keyboard hidden");
        }
        if (swkbd_shown) {
            SharedMenu::SwkbdPanel::Output kb;
            swkbd.Frame(in, fin.have_input, fin.now_ns, &kb, menu_pad);
            if (kb.pixels) {
                out->upload[static_cast<int>(OverlayImage::Panel)] = {
                    kb.pixels, static_cast<uint32_t>(swkbd.TextureWidth()),
                    static_cast<uint32_t>(swkbd.TextureHeight()), fresh && kb.ready};
                if (kb.ready) {
                    fresh = false;
                }
            }
            OverlayQuad& q = out->quads[kQuadPanel];
            q.visible = kb.ready;
            q.image = OverlayImage::Panel;
            q.pose = ToXr(swkbd.Pose());
            q.width_m = swkbd.Width();
            q.height_m = swkbd.Height();
            pointer_hand = kb.active_hand;
            if (fin.have_input) {
                Beams(in, kb.ends, kb.active_hand, out);
            }
            return;
        }
        SharedMenu::Panel::Output shown;
        Handle(menu.Frame(host, in, fin.have_input, fin.now_ns, &shown, menu_pad));
        if (!IsOpen()) {
            return;
        }
        pointer_hand = shown.active_hand;
        if (shown.pixels) {
            out->upload[static_cast<int>(OverlayImage::Panel)] = {
                shown.pixels, static_cast<uint32_t>(menu.TextureWidth()),
                static_cast<uint32_t>(menu.TextureHeight()), fresh && shown.shown};
            if (shown.shown) {
                fresh = false;
            }
        }
        OverlayQuad& q = out->quads[kQuadPanel];
        q.visible = shown.shown; // not the picture of an earlier opening
        q.image = OverlayImage::Panel;
        q.pose = ToXr(menu.Pose());
        q.width_m = menu.Width();
        q.height_m = menu.Height();
        if (fin.have_input) {
            Beams(in, shown.ends, shown.active_hand, out);
        }
    }

    /// PSXR next-visuals: Azahar VR's Visuals::Frame, the stats part (vr/vis/stats_overlay.h):
    /// the menu's panel (or PSXR's window as the menu) to go beside, the screen and the panels not
    /// to go behind, the left controller for the wrist.
    void StatsFrame(const FrameInput& fin, const Fx::InputFrame& in, bool head_valid,
                    const Fx::Posef& head, FrameOverlay* out) {
        Vis::StatsView v;
        v.where = WhereNow();
        v.game_live = core != nullptr && core->Running();
        v.have_input = fin.have_input;
        v.now_ns = fin.now_ns;
        v.head_valid = head_valid;
        v.head = head;
        const OverlayQuad& panel = out->quads[kQuadPanel];
        const OverlayQuad& window = out->quads[kQuadWindow];
        const OverlayQuad* menu_quad = panel.visible ? &panel
                                       : (in_window && window.visible) ? &window
                                                                        : nullptr;
        if (v.where == Vis::Where::Menu && menu_quad) {
            v.menu_shown = true;
            v.menu_pose = FromXr(menu_quad->pose);
            v.menu_width = menu_quad->width_m;
            v.menu_height = menu_quad->height_m;
        }
        if (fin.screen.visible) {
            v.obstacles.push_back({FromXr(fin.screen.pose), fin.screen.width_m, fin.screen.height_m,
                                   true, fin.screen.curve_radius_m});
        }
        v.screen_shown = fin.screen.visible; // PSXR next-visuals
        for (const int slot : {kQuadWindow, kQuadKbKeys, kQuadPanel}) {
            const OverlayQuad& q = out->quads[static_cast<size_t>(slot)];
            if (q.visible) {
                v.obstacles.push_back({FromXr(q.pose), q.width_m, q.height_m, true, 0.0f});
            }
        }
        v.left_tracked = activity[0].Tracked();
        v.left_aim = activity[0].Pose();
        static_cast<void>(in);
        stats.Frame(v, out);
    }

    /// PSXR next-visuals: Azahar VR's Visuals::Frame, the controllers part (visuals.cpp, its
    /// ModelInputsFor): Show Controllers and Controllers in Front of Screen read every frame (per
    /// game), none while the Background shows the room (layer_plan.h); each hand shown while it is
    /// tracked and its model has not faded out (HandActivity::Model), at PoseAhead. The session
    /// draws them (vr/vis/controller_pass.h). Quest and XR Elite have no models (Azahar VR's
    /// g_frame_controller_models is false there): nothing is asked for.
    void ControllersFrame(const FrameInput& fin, const Fx::InputFrame& in, FrameOverlay* out) {
        ControllerFrame& cf = out->controllers;
        cf = {};
#if !defined(__ANDROID__)
        const UI::SettingValues v = UI::ReadSettings(*opt.settings, core ? game.key : std::string());
        const auto value = [&](UI::SettingId id) {
            return static_cast<int>(std::lround(v.game[static_cast<size_t>(id)]));
        };
        // PSXR next-picture: the game's own Background, as Azahar's per-game vr_background
        const bool passthrough_shown =
            value(UI::SettingId::Background) == Keys::kBackgroundPassthrough && fin.passthrough_ok;
        // Azahar VR's g_frame_controller_models: no Steam Frame controllers in other
        // controllers' place (its controls' scheme; here the bound interaction profile).
        cf.wanted = profile == UI::Profile::Frame &&
                    Vis::ControllerModelsWanted(value(UI::SettingId::ShowControllers) != 0,
                                                passthrough_shown);
        cf.choice = static_cast<uint32_t>(std::clamp(value(UI::SettingId::ControllersInFront), 0, 3));
        if (!cf.wanted) {
            return;
        }
        const auto f = [](bool b) { return b ? 1.0f : 0.0f; };
        for (int h = 0; h < 2; h++) {
            const auto i = static_cast<size_t>(h);
            ControllerHand& out_hand = cf.hands[i];
            out_hand.shown = fin.have_input && activity[i].Tracked() &&
                             activity[i].Model() > 0.02f && !in.hand[i].mouse;
            out_hand.aim = ToXr(activity[i].PoseAhead());
            out_hand.fade = activity[i].Model();
            const Fx::HandInput& hand = in.hand[i];
            auto& m = out_hand.input;
            m[FrameXr::Vis::kInTrigger] = hand.trigger;
            m[FrameXr::Vis::kInGrip] = hand.grip;
            m[FrameXr::Vis::kInStickX] = hand.stick.x;
            m[FrameXr::Vis::kInStickY] = hand.stick.y;
            m[FrameXr::Vis::kInStickClick] = f(hand.stick_click);
            m[FrameXr::Vis::kInBumper] = f(hand.bumper);
            if (h == 1) {
                m[FrameXr::Vis::kInA] = f(in.a);
                m[FrameXr::Vis::kInB] = f(in.b);
                m[FrameXr::Vis::kInX] = f(in.x);
                m[FrameXr::Vis::kInY] = f(in.y);
                m[FrameXr::Vis::kInMenu] = f(in.menu);
            } else {
                m[FrameXr::Vis::kInView] = f(in.view);
                m[FrameXr::Vis::kInDpadUp] = f(in.dpad_up);
                m[FrameXr::Vis::kInDpadDown] = f(in.dpad_down);
                m[FrameXr::Vis::kInDpadLeft] = f(in.dpad_left);
                m[FrameXr::Vis::kInDpadRight] = f(in.dpad_right);
            }
        }
#else
        static_cast<void>(fin);
        static_cast<void>(in);
#endif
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
            Fx::Vec3f end = ends[static_cast<size_t>(h)]
                                ? *ends[static_cast<size_t>(h)]
                                : ray.origin + ray.direction * kBeamLength;
            // PSXR next-visuals: Azahar VR's visuals.cpp: the stats in front (also in a game:
            // what a grip there holds), or beside the menu, stop the beam.
            if (const Fx::PanelQuad sq = stats.ShownQuad(); sq.visible) {
                const Fx::QuadHit hit = Fx::IntersectQuad(ray, sq);
                if ((hit.in_bounds || (stats.GrabHand() == h && hit.on_plane)) && hit.t > 0.0f &&
                    hit.t < Fx::Dot(end - ray.origin, ray.direction)) {
                    end = hit.point_world;
                }
            }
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
};

VrShell::VrShell(ShellOptions options) : s{std::make_unique<State>(this, std::move(options))} {
    // PSXR covers: the feed's toasts and its Download Thumbnails? (Azahar's FrameGames hooks)
    Covers::ShellHooks hooks;
    hooks.toast = [this](const std::string& text) { ShowToast(text, FrameXr::ToastTime::Long); };
    hooks.confirm = [this](const std::string& title, const std::string& body,
                           const std::string& yes, const std::string& no,
                           std::function<void(bool)> answer) {
        std::function<void(int)> earlier;
        {
            std::scoped_lock lock{s->games_mutex};
            earlier = std::exchange(s->notice_answer, [answer = std::move(answer)](int choice) {
                answer(choice == 1);
            });
            s->notice = {};
            s->notice.kind = FrameXr::Menu::ModsDialogKind::Notice;
            s->notice.mod = title; // Notice: `mod` the title, `other` the body
            s->notice.other = body;
            s->notice.confirm = yes;
            s->notice.cancel = no;
            s->notice_new = true;
        }
        if (earlier) {
            earlier(0); // as Azahar's: a new question answers the open one with no
        }
    };
    Covers::SetShellHooks(std::move(hooks));
    // PSXR online: the RomM session's messages (Boto's PostAnswer)
    Online::RomM::SetToast([this](const std::string& text) { ShowToast(text, FrameXr::ToastTime::Long); });
}

VrShell::~VrShell() {
    Online::RomM::SetToast({});
    Covers::SetShellHooks({});
}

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
    // PSXR next-controls: Undo Load is for the session: its file goes with it (Azahar's
    // FrameAutosaveStop); the autosaves' clock starts with the game.
    if (!core && st.core && !st.game.key.empty()) {
        std::error_code ec;
        std::filesystem::remove(st.UndoPath(), ec);
    }
    st.undo_available = st.undo_saved = false;
    st.undo_text.clear();
    if (core) {
        st.autosave.Boot(SteadyMs());
        st.frames_seen = 0;
        st.states_pending = 0;
        st.autosaves_asked.clear(); // the last game's quit is answered by now (ContinuePlay)
    } else {
        st.autosave.Stop();
    }
    // PSXR next-scale: World Scale's ease starts again with the new game (its value at once).
    if (core != st.core || game.key != st.game.key) {
        WorldScale::Reset();
        LensScale::Reset();
        st.world_grip.Cancel();
        st.scale_chord = {};
        st.scale_nudger.Reset();
        st.world_grabbed = false;
        st.world_live = -1.0f;
        st.world_caps_ns = 0;
        st.place_hand = -1;
        st.place_reset_ns = 0;
        st.game_lens = 0.0f;
        st.lens_held = 0;
    }
    const bool had_core = st.core != nullptr;
    st.core = core;
    st.game = game;
    st.paused_by_menu = false;
    if (!core && st.mem_asking) {
        // PSXR next-memory: the game went another way (View held, it ended): its question goes too
        // (Azahar's dialog cleanup at game stop)
        st.mem_asking = st.mem_opened_menu = st.mem_textures = false;
        st.mem_textures_off = {};
        st.mem_test_answer.clear();
        std::scoped_lock games_lock{st.games_mutex};
        st.notice_answer = {};
        st.notice = {};
        st.notice_new = true;
    }
    if (core) {
        st.user_stop = st.playing_next = st.open_games = false;
        if (!had_core) {
            st.close_menu = true; // started from PSXR's Window over the menu: the game, not the menu
        }
        st.ConfigPads();
        st.display_check = true;
        VR_LOG_INFO("shell: %s \"%s\", states in %s", core->Console(), game.key.c_str(),
                    game.states_dir.c_str());
    } else {
        // Close Game: the Games tab, to pick the next one (not when one is on its way).
        // A PS1 or PSP game's end says "no core" twice: the second leaves the first's as it is.
        if (st.user_stop) {
            st.open_games = !st.playing_next;
        }
        st.user_stop = st.playing_next = false;
    }
    Covers::GameRunning(core != nullptr); // PSXR next-files: the new games' question waits
    st.FillHost(false);
}

void VrShell::MemoryEvent(FrameXr::MemWatch::Action action, uint64_t used, uint64_t max,
                          uint64_t texture_bytes, std::function<void()> textures_off) {
    std::scoped_lock lock{s->mem_mutex};
    s->mem_events.push_back({action, used, max, texture_bytes, std::move(textures_off)});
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
            ps1 += g.system == Common::GameSystem::PS1;
            ps2 += g.system == Common::GameSystem::PS2;
            psp += g.system == Common::GameSystem::PSP;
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
    // PSXR next-files: the mods service's toasts and Install from Zip's Custom Shader pick
    std::string text;
    bool stays = false;
    if (DynamicRes::TakeToast(&text, &stays)) { // Optimize's progress
        VR_LOG_INFO("shell: toast \"%s\"", text.c_str());
        ShowToast(text, stays ? FrameXr::ToastTime::Long : FrameXr::ToastTime::Short);
    }
    if (const auto plan = FrameXr::Optimize::TakePlan()) {
        st.ApplyOptimize(*plan);
    }
    for (const Mods::Bus::ToastText& t : Mods::TheBus().TakeToasts()) {
        st.owner->ShowToast(t.text, t.long_time ? FrameXr::ToastTime::Long : FrameXr::ToastTime::Short);
    }
    for (const Mods::Bus::ShaderPick& p : Mods::TheBus().TakeShaderPicks()) {
        if (st.opt.settings) {
            SharedMenu::PickCustomShader(*st.opt.settings, p.path, p.per_game,
                                         st.core ? st.game.key : std::string());
        }
    }
    st.passthrough_ok = in.passthrough_ok; // PSXR android
    out->menu_open = st.IsOpen(); // Eye-Tracked Convergence rests
    st.display_period_ns = in.display_period_ns; // PSXR next-picture
    st.can_curve = in.can_curve;           // PSXR next-rows
    st.display_hz = in.display_hz;
    st.late_frames = in.late_frames;
    // PSXR next-scale: Show Stats times the game's GPU work too (Azahar's vk_gpu_busy.cpp gate).
    if (in.now_ns - st.stats_shown_ns >= 250'000'000) {
        st.stats_shown_ns = in.now_ns;
        DynamicRes::NoteStatsShown(st.opt.settings && st.opt.settings->GetBool(Keys::kShowStats, Keys::kShowStatsDefault));
    }
    // PSXR next-visuals: and while the stats panel shows (Show Stats), the same rows.
    const bool stats_rows = st.stats.WantsRows(st.WhereNow());
    if ((st.IsOpen() || stats_rows) && in.now_ns - st.stats_at_ns >= 1'000'000'000) {
        st.stats_at_ns = in.now_ns;
        st.FillStats();
        if (stats_rows && !st.host.stats.empty()) {
            st.stats.SetRows(st.stats_source.LastRows());
        }
    }
    // PSXR next-rows: the screen as shown, each time its size, curve or place changes (Primary
    // Screen Size, Screen Curve and Reset Position's effect).
    if (in.screen.visible) {
        const ScreenShown& sh = in.screen;
        const auto far_from = [](const XrVector3f& a, const XrVector3f& b) {
            return std::abs(a.x - b.x) + std::abs(a.y - b.y) + std::abs(a.z - b.z) > 0.01f;
        };
        if (!st.screen_logged || std::abs(sh.width_m - st.screen_seen.width_m) > 0.005f ||
            std::abs(sh.height_m - st.screen_seen.height_m) > 0.005f ||
            std::abs(sh.curve_radius_m - st.screen_seen.curve_radius_m) > 0.005f ||
            far_from(sh.pose.position, st.screen_seen.pose.position)) {
            st.screen_logged = true;
            st.screen_seen = sh;
            VR_LOG_INFO("shell: screen shown %.2f x %.2f m, curve radius %.2f m, at %.2f, %.2f, %.2f",
                        sh.width_m, sh.height_m, sh.curve_radius_m, sh.pose.position.x,
                        sh.pose.position.y, sh.pose.position.z);
        }
    }
    {
        std::deque<DoneResult> results;
        {
            std::scoped_lock done_lock{done_mutex};
            results.swap(done);
        }
        for (const DoneResult& d : results) {
            const CoreCommandResult& r = d.result;
            VR_LOG_INFO("shell: %s %s%s%s", CommandName(r.command), r.ok ? "ok" : "failed",
                        r.detail.empty() ? "" : ": ", r.detail.c_str());
            st.StateDone(d); // PSXR next-controls: autosaves and Undo Load
            // Azahar VR's toasts once the quick save is there, or loaded (citra_qt.cpp).
            if (d.quick && r.ok && r.command == CoreCommand::SaveState) {
                st.ShowToastText("Quick Saved");
            } else if (d.quick && r.ok && r.command == CoreCommand::LoadState) {
                st.ShowToastText("Quick Loaded");
            } else if (!r.ok && r.command == CoreCommand::SaveState && d.tag == kTagNone) {
                st.ShowToastText("Couldn't Save State"); // Azahar VR's, for a slot or a quick save
            } else if (!r.ok && r.command == CoreCommand::LoadState) {
                st.ShowToastText("This Save State Couldn't Be Loaded");
            }
            if (r.command == CoreCommand::SaveState) {
                st.FillHost(false);
            }
        }
    }
    // PSXR next-controls: the autosaves' clock (a frame made in the last second, the timer) and
    // the card's pictures as they come.
    if (st.core) {
        const uint64_t frames = st.core->Frames();
        if (frames != st.frames_seen) {
            st.frames_seen = frames;
            st.frames_moved_ms = SteadyMs();
        }
    }
    st.AutosaveTick();
    if (st.thumbs.TakeNew()) {
        st.FillAutosaves();
    }
    // The store changed (the Qt pages, or the menu): the pad's config again (the menu reads the
    // store every frame).
    const bool store_changed = st.store_changed.exchange(false);
    if (store_changed) {
        st.ConfigPads();
    }
    if (st.IsOpen() && (store_changed || SteadyMs() - st.game_3d_ms >= 500)) {
        st.FillGame3D();
    }
    // The core names its console once it loaded the game.
    const std::string console = st.core ? st.core->Console() : "";
    if (in.profile != st.profile_path || console != st.console) {
        st.profile_path = in.profile;
        st.console = console;
        st.profile = ProfileOf(in.profile);
        // PSXR next-scale: Azahar's texts that name controls (World Scale's tooltip) follow the
        // controllers in use, as its XR thread sets them (input/controls_in_use.h).
        FrameXr::Input::g_profile_seen.store(!in.profile.empty(), std::memory_order_relaxed);
        FrameXr::Input::g_pc_scheme_active.store(st.profile != UI::Profile::Frame,
                                                 std::memory_order_relaxed);
        st.ConfigPads();
        st.FillHost(st.IsOpen());
    }
    // The game (or the Analog button) switched its controller between analog and digital: Left
    // Stick's Auto follows.
    if (const bool digital = st.core && st.core->PadDigital(); digital != st.pad_digital) {
        st.pad_digital = digital;
        st.ConfigPads();
    }
    // The Analog button was pressed: a toast once the pad's mode has changed (a paused game takes it later).
    if (!st.core) {
        st.analog_from = -1;
    } else if (st.analog_from >= 0) {
        const int now = st.core->PadAnalog();
        if (now >= 0 && now != st.analog_from) {
            st.ShowToastText(now ? "Analog On" : "Analog Off"); // draft
            VR_LOG_INFO("shell: the controller is in %s mode", now ? "analog" : "digital");
            st.analog_from = -1;
        }
    }
    static const Fx::InputFrame kNone{};
    // PSXR next-visuals: Azahar VR's order (Visuals::TakeInput before the mapper): a grip with the
    // beam on the stats holds them, and that hand's grip and stick reach neither the screen's grip
    // nor the game.
    Fx::InputFrame taken = in.have_input && in.input ? *in.input : kNone;
    Fx::Posef head{{0, 0, 0, 1}, {0, 0, 0}};
    const bool head_valid = HeadNow(in, &head);
    st.stats.TakeInput(st.WhereNow(), taken, in.have_input, head_valid, head);
    FrameInput in_taken = in;
    in_taken.input = in.have_input && in.input ? &taken : nullptr;
    const Fx::InputFrame& input = taken;
    if (!in.have_input && st.had_input) {
        st.filter.Reset(); // not FOCUSED: nothing held counts
        st.gamepads.Reset();
    }
    st.had_input = in.have_input;
    // PSXR display: a new session (a new shell, or the runtime began again): the window's and
    // the keyboard's pictures go to its new swapchains, the beams' too.
    if (st.last_frame == 0 || in.frame < st.last_frame) {
        WindowPanel::Destroy();
        st.beam_sent = false;
        st.stats.NewSession(); // PSXR next-visuals: Azahar's Visuals::Create
    }
    st.last_frame = in.frame;

    // PSXR display: Azahar VR's grip on the game's screen (the Frame's grips),
    // before the pad: the hand that holds it keeps its stick and the D-pad from the game.
    // PSXR next-scale: in Immersive the grip is World Scale's (Azahar's Full modes), not the
    // screen's; outside it the screen's grab as before.
    const int world_hand = st.ImmersiveFrame(in, input, head_valid, head, out);
    const bool world_on = world_hand >= 0 || st.immersive_on;
    st.screen_grab.SetGame(st.core ? st.game.key : std::string());
    // With the menu open too, where a beam shows what it is on (Azahar VR: the menu shut only). In
    // the owner's Frame test of 2026-12-24 five of nine grips were tried there and took nothing. A
    // beam on the menu moves the menu.
    const bool menu_up = st.IsOpen() && !st.in_window && !st.swkbd_shown;
    std::array<bool, 2> on_menu{};
    if (menu_up) {
        for (size_t h = 0; h < 2; h++) {
            const Fx::QuadHit hit =
                Fx::IntersectQuad(Fx::RayFromPose(input.hand[h].aim),
                                  {st.menu.Pose(), st.menu.Width(), st.menu.Height(), true, 0.0f});
            on_menu[h] = hit.on_plane && hit.in_bounds;
        }
    }
    st.screen_grab.Update(
        in_taken,
        st.core && (menu_up || !st.IsOpen()) && st.profile == UI::Profile::Frame && !world_on, on_menu,
        out,
        [&st](const std::string& t, FrameXr::ToastTime time) { st.owner->ShowToast(t, time); },
        [&st](int dir) { return st.StepScreenCurve(dir); });
    st.filter.SetScreenHeld(world_hand >= 0 ? world_hand : st.screen_grab.HoldingHand());

    ShellPad game_pad;
    st.menu_pad = {};
    if (in.have_input) {
        const In::ControllerState headset = Controllers(input, st.profile);
        In::PadOutput o = st.filter.Update(headset, in.now_ns, st.IsOpen());
        In::TheGamepads().Take(&st.gamepad_states);
        const In::Gamepads::Output pads = st.gamepads.Update(
            st.gamepad_states, headset, st.profile == UI::Profile::Frame,
            [&st](const In::GamepadState& g) { return st.GamepadSettingsFor(g); }, in.now_ns,
            st.IsOpen());
        In::MergeInto(pads.game, &o);
        st.menu_pad = pads.menu;
        st.host.gamepads = st.gamepads.Connected();
        In::TheGamepads().SetInUse(st.gamepads.InUse());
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
        // Azahar VR's controls.cpp: "Stopping..." from half the View hold, taken back if View is
        // let go first (PadFilter's `stopping` is above 0 from half the hold on).
        if (!st.IsOpen()) {
            if (o.events.stopping > 0.0f && !st.stopping_shown) {
                st.stopping_shown = true;
                st.ShowToastText(kStoppingText);
            } else if (o.events.stopping <= 0.0f && st.stopping_shown && !o.events.stop) {
                st.stopping_shown = false;
                st.HideToastText(kStoppingText);
            }
            if (o.events.stop) {
                st.stopping_shown = false;
            }
        }
        const bool toggle_menu = st.toggle_menu.exchange(false); // PSXR desktop: the hotkey
        if (toggle_menu && st.IsOpen()) {
            VR_LOG_INFO("shell: the menu hotkey: shut");
            st.Close();
        } else if (o.events.open_menu && st.IsOpen()) { // a gamepad's Open Menu button
            if (!st.menu.Listening()) {
                VR_LOG_INFO("shell: a gamepad's Open Menu: shut");
                st.Close();
            }
        } else if ((o.events.open_menu || toggle_menu) && !st.IsOpen()) {
            // PSXR qt-cores: no game (pcsx2-qt idle in VR): the Games tab, a game's buttons
            // would do nothing.
            st.Open(input, true, st.core ? Menu::Tab::Main : Menu::Tab::Games);
        } else if (Mods::TheBus().TakeOpenMenu() && st.core && !st.IsOpen()) {
            // The crash guard turned something off: Azahar's menu on the Mods tab (menu_mods.cpp)
            VR_LOG_INFO("shell: the menu opens for what the crash guard turned off");
            st.Open(input, true, Menu::Tab::Mods);
        } else if (!st.IsOpen() && o.events.quick_save) {
            st.QuickSave();
        } else if (!st.IsOpen() && o.events.quick_load) {
            st.QuickLoad();
        } else if (!st.IsOpen() && o.events.stop) {
            VR_LOG_INFO("shell: View held: close game");
            st.Stop();
        } else if (!st.IsOpen() && o.events.fast_forward) {
            st.ToggleFastForward();
        } else if (!st.IsOpen() && o.events.reset_view) {
            VR_LOG_INFO("shell: reset the screen (pad)");
            st.recentre = true;
            st.ResetWindow(false);
            st.ShowToastText("Position Reset"); // Azahar VR's reset_placement
        } else if (!st.IsOpen() && o.events.stereo_or_immersive) {
            st.StereoToggle();
        } else if (!st.IsOpen() && o.events.left_stick_mode_toggle) {
            st.ToggleLeftStick();
        } else if (!st.IsOpen() && o.events.vr_or_flat && st.opt.switch_to_flat) {
            VR_LOG_INFO("shell: VR or Flat (pad): Flat");
            st.opt.switch_to_flat(); // PSXR desktop
        }
    }
    if (st.close_menu.exchange(false) && st.IsOpen()) {
        st.Close(); // PSXR desktop: Flat took the game
    }
    st.MemoryFrame(input); // PSXR next-memory
    if (st.display_check.exchange(false)) {
        st.RefuseImmersive();
    }
    if (st.recentre) {
        st.screen_grab.Reset(); // Azahar VR's ResetPlacement: the game's saved place goes too
        st.stats.Recentre();    // PSXR next-visuals: Azahar's RecentreStats
    }
    out->recentre_screen = std::exchange(st.recentre, false);
    if (st.open_games && st.IsOpen()) {
        // The game went while the menu shows (a PS2 game's Close Game ends a moment later): the
        // menu already has no Main tab; it must not open again once it is shut.
        st.open_games = false;
    } else if (st.open_games && in.have_input) {
        st.open_games = false;
        st.Open(input, true, Menu::Tab::Games);
    }
    {
        std::scoped_lock games_lock{st.games_mutex};
        if (st.games_new) {
            st.games_new = false;
            st.host.games = st.games;
        }
        if (st.notice_new) { // PSXR covers
            st.notice_new = false;
            st.host.notice = st.notice;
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
    // The menu's swapchain and the beams' picture before it first opens: that frame only copies.
    if (!st.beam_sent) {
        st.beam_sent = true;
        OverlayPixels& panel = out->upload[static_cast<int>(OverlayImage::Panel)];
        panel.width = static_cast<uint32_t>(st.menu.TextureWidth());
        panel.height = static_cast<uint32_t>(st.menu.TextureHeight());
        panel.prepare = true;
        out->upload[static_cast<int>(OverlayImage::Beam)] = {
            st.beam_art.data(),
            static_cast<uint32_t>(FrameXr::Vis::kBeamLevels * FrameXr::Vis::kBeamTexWidth),
            static_cast<uint32_t>(FrameXr::Vis::kBeamTexHeight)};
    }
    if (st.IsOpen()) {
        Fx::InputFrame menu_input = input;
        if (const int h = st.screen_grab.HoldingHand(); h >= 0) { // it moves the screen, not the menu's rows
            menu_input.hand[static_cast<size_t>(h)].stick = {};
            menu_input.dpad_up = menu_input.dpad_down = menu_input.dpad_left = menu_input.dpad_right = false;
        }
        st.MenuFrame(in, menu_input, out);
    }
    if (!st.IsOpen()) {
        out->quads = {}; // a click that closed it: no beams either
        // PSXR display: no game and the menu shut: PSXR's window (Azahar's home panel).
        if (!st.core && WindowPanel::Enabled()) {
            st.Window(in, input, out);
        } else {
            WindowPanel::Hide();
        }
        // PSXR display: a grip holds the game's screen: its beam and the mapper's cursor dot
        // where it meets the screen (Azahar VR's AddCursor).
        XrPosef dot;
        float dot_m = 0.0f;
        if (st.core && in.have_input && st.screen_grab.Cursor(&dot, &dot_m)) {
            std::array<std::optional<Fx::Vec3f>, 2> ends;
            const int h = st.screen_grab.HoldingHand();
            ends[static_cast<size_t>(h)] = Fx::Vec3f{dot.position.x, dot.position.y, dot.position.z};
            st.Beams(input, ends, h, out);
            WindowPanel::CursorDot(dot, dot_m, out);
        }
        // PSXR next-visuals: a grip holds the stats: that hand's beam to them (Azahar VR draws
        // the beams in a game; PSXR only while a grip holds something).
        if (const int h = st.stats.GrabHand(); st.core && in.have_input && h >= 0) {
            st.Beams(input, {}, h, out);
        }
    }
    // Who has the gamepads, for the host (PsxrDesktop.cpp): the menu, the game, or PSXR's window.
    In::TheGamepads().menu_open.store(st.IsOpen(), std::memory_order_relaxed);
    In::TheGamepads().taken.store((st.IsOpen() || st.core) && !(st.IsOpen() && st.in_window),
                                  std::memory_order_relaxed);
    st.StatsFrame(in, input, head_valid, head, out);
    st.ControllersFrame(in, input, out); // PSXR next-visuals
    st.Toast(in, out);
}

void VrShell::GameEnded(const std::string& reason) {
    {
        std::scoped_lock lock{core_mutex};
        VR_LOG_INFO("shell: the game ended on its own%s%s: the Games tab", reason.empty() ? "" : ": ",
                    reason.c_str());
        s->open_games = true;
    }
    if (!reason.empty()) {
        ShowToast(reason, FrameXr::ToastTime::Long); // Azahar VR's one-shot messages: Long
    }
}

void VrShell::ToggleMenu() {
    s->toggle_menu = true;
}

void VrShell::CloseMenu() {
    s->close_menu = true;
}

void VrShell::ShowToast(const std::string& text, FrameXr::ToastTime time) {
    VR_LOG_INFO("shell: toast \"%s\"", text.c_str());
    s->hud.Show(text, time);
}

void VrShell::ShowNotice(const Achievements::Notice& n) {
    VR_LOG_INFO("shell: notice \"%s\" (%s)", n.title.c_str(), n.detail.c_str());
    const bool progress = n.kind == Achievements::Notice::Kind::Progress;
    s->hud.ShowCard({n.title, n.detail, n.badge,
                     progress ? FrameXr::ToastTime::Short : FrameXr::ToastTime::Long, progress, {}});
}

} // namespace PSXR::VR
