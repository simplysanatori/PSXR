// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-files: Azahar VR's swkbd_panel.cpp (c00087c07), function by function: the requests
// (OpenGameKeyboard and the rest) and SwkbdPanel. Left out: the 3DS applet's own parts (the test
// request AZAHARFRAME_TEST_SWKBD, the keys the Qt side passes on: PSXR's Qt window is not on view
// while the keyboard shows), the swapchain (the shell uploads to the menu's image).

#include "vr/shared_menu/menu_keyboard.h"
#include "vr/shared_menu/menu_pad.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <utility>
#include <vector>

#include "frame_xr/menu/md3.h"
#include "frame_xr/menu/swkbd_view.h"
#include "vr/keyboard/phys_keyboard.h"
#include "vr/log.h"

namespace PSXR::VR::SharedMenu {

namespace {

constexpr float kPress = 0.55f, kLetGo = 0.40f;            ///< trigger hysteresis
constexpr float kRepeatFirst = 0.5f, kRepeatEvery = 0.07f; ///< Backspace held (seconds)

/// Azahar's GameKeyboardKey: a key from a physical keyboard.
enum class GameKeyboardKey { Backspace, Delete, Left, Right, Home, End, Enter, NewLine, Escape };

struct KeyEvent {
    bool is_text = false;
    std::string text;
    GameKeyboardKey key = GameKeyboardKey::Enter;
};

/// The request, shared by every thread.
struct Requests {
    std::mutex mutex;
    uint64_t seq = 0;   ///< bumped by each request
    bool open = false;  ///< `done` not yet called
    bool fresh = false; ///< the XR side has not taken `spec` yet
    Swkbd::Spec spec;
    uint8_t cancel_id = 0;
    bool over_menu = false; ///< Spec::over_menu of the open request
    std::function<void(const SwkbdOutcome&)> done;
    std::deque<KeyEvent> keys;
};

Requests& Req() {
    static Requests r;
    return r;
}

std::atomic<bool> g_showing{false};

KeyEvent FromKeyAction(const FrameXr::Input::KeyAction& a) {
    using K = FrameXr::Input::KeyActionKind;
    switch (a.kind) {
    case K::Text:
        return {true, a.text, GameKeyboardKey::Enter};
    case K::Backspace:
        return {false, {}, GameKeyboardKey::Backspace};
    case K::Delete:
        return {false, {}, GameKeyboardKey::Delete};
    case K::Left:
        return {false, {}, GameKeyboardKey::Left};
    case K::Right:
        return {false, {}, GameKeyboardKey::Right};
    case K::Home:
        return {false, {}, GameKeyboardKey::Home};
    case K::End:
        return {false, {}, GameKeyboardKey::End};
    case K::NewLine:
        return {false, {}, GameKeyboardKey::NewLine};
    case K::Escape:
        return {false, {}, GameKeyboardKey::Escape};
    case K::Enter:
    default:
        return {false, {}, GameKeyboardKey::Enter};
    }
}

/// Takes `done` if request `seq` is still open (any thread): the caller calls it, unlocked.
std::function<void(const SwkbdOutcome&)> TakeDone(uint64_t seq) {
    Requests& r = Req();
    std::scoped_lock lock{r.mutex};
    if (!r.open || (seq != 0 && seq != r.seq)) {
        return {};
    }
    r.open = false;
    r.fresh = false;
    r.keys.clear();
    return std::move(r.done);
}

/// A key's name in the places log: what it types, or what it is.
std::string KeyName(const Swkbd::Key& k, const Swkbd::Spec& spec) {
    switch (k.kind) {
    case Swkbd::KeyKind::Char:
        return Swkbd::ToUtf8(std::u32string(1, k.ch));
    case Swkbd::KeyKind::Shift:
        return "Shift";
    case Swkbd::KeyKind::Backspace:
        return "Backspace";
    case Swkbd::KeyKind::Space:
        return "Space";
    case Swkbd::KeyKind::Enter:
        return "Enter";
    case Swkbd::KeyKind::PageSwitch:
        return "Page " + k.label;
    case Swkbd::KeyKind::Button:
        return k.button >= 0 && k.button < static_cast<int>(spec.buttons.size())
                   ? "Button " + spec.buttons[static_cast<std::size_t>(k.button)].label
                   : "Button";
    }
    return k.label;
}

} // namespace

void SetGameKeyboardHost(bool showing) {
    g_showing.store(showing);
    if (!showing) {
        CancelGameKeyboard(true);
    }
}

bool OpenGameKeyboard(Swkbd::Spec spec, std::function<void(const SwkbdOutcome&)> done) {
    if (!g_showing.load()) {
        return false;
    }
    const uint8_t cancel_id = Swkbd::Model(spec).CancelId();
    std::function<void(const SwkbdOutcome&)> old;
    {
        Requests& r = Req();
        std::scoped_lock lock{r.mutex};
        if (r.open) {
            old = std::move(r.done); // never two at once
        }
        r.seq++;
        r.open = true;
        r.fresh = true;
        r.over_menu = spec.over_menu;
        r.spec = std::move(spec);
        r.cancel_id = cancel_id;
        r.done = std::move(done);
        r.keys.clear();
    }
    if (old) {
        old({});
    }
    VR_LOG_INFO("menu: game keyboard: asked for");
    return true;
}

bool GameKeyboardOpen() {
    Requests& r = Req();
    std::scoped_lock lock{r.mutex};
    return r.open;
}

bool GameKeyboardOverMenu() {
    Requests& r = Req();
    std::scoped_lock lock{r.mutex};
    return r.open && r.over_menu;
}

void CancelGameKeyboard(bool fallback) {
    uint8_t cancel_id;
    {
        Requests& r = Req();
        std::scoped_lock lock{r.mutex};
        cancel_id = r.cancel_id;
    }
    auto done = TakeDone(0);
    if (!done) {
        return;
    }
    VR_LOG_INFO("menu: game keyboard: %s", fallback ? "VR ended" : "closed");
    SwkbdOutcome o;
    o.shown = !fallback;
    o.button = cancel_id;
    done(o);
}

bool CancelMenuKeyboard() {
    uint8_t cancel_id;
    uint64_t seq;
    {
        Requests& r = Req();
        std::scoped_lock lock{r.mutex};
        if (!r.open || !r.over_menu) {
            return false;
        }
        cancel_id = r.cancel_id;
        seq = r.seq;
    }
    auto done = TakeDone(seq);
    if (!done) {
        return false;
    }
    VR_LOG_INFO("menu: game keyboard: closed with the menu");
    SwkbdOutcome o;
    o.shown = true;
    o.button = cancel_id;
    done(o);
    return true;
}

struct SwkbdPanel::Shared {
    std::mutex mutex;
    std::condition_variable cv;
    bool quit = false;
    bool job = false;
    uint64_t job_seq = 0;
    std::optional<Swkbd::Model> job_model;
    int job_hover = -1, job_pressed = -1;
    uint64_t done_seq = 0;
    std::vector<uint32_t> pixels;
};

SwkbdPanel::SwkbdPanel(float px_per_dp_)
    : px_per_dp{px_per_dp_},
      tex_w{static_cast<int>(Swkbd::kPanelW * px_per_dp_ + 0.5f)},
      tex_h{static_cast<int>(Swkbd::kPanelH * px_per_dp_ + 0.5f)},
      keyboards{std::make_unique<FrameXr::Input::PhysicalKeyboards>()},
      shared{std::make_unique<Shared>()} {
    worker = std::thread([this] { Worker(); });
}

SwkbdPanel::~SwkbdPanel() {
    if (model) {
        CancelGameKeyboard(true);
        model.reset();
    }
    keyboards->Close();
    {
        std::scoped_lock lock{shared->mutex};
        shared->quit = true;
    }
    shared->cv.notify_all();
    if (worker.joinable()) {
        worker.join();
    }
}

bool SwkbdPanel::Poll() {
    std::deque<KeyEvent> keys;
    {
        Requests& r = Req();
        std::scoped_lock lock{r.mutex};
        if (r.open && r.fresh) {
            r.fresh = false;
            request = r.seq;
            model.emplace(r.spec);
            hover = pressed = press_hand = -1;
            trigger_down = {true, true}; // held from the menu: no key until let go
            a_down = b_down = true;
            places_logged.clear();
            VR_LOG_INFO("menu: game keyboard: open (\"%s\", %zu buttons, up to %d characters%s)",
                        model->GetSpec().hint.c_str(), model->GetSpec().buttons.size(),
                        model->GetSpec().max_length,
                        model->GetSpec().multiline ? ", multi-line" : "");
        } else if (model && (!r.open || r.seq != request)) {
            model.reset(); // answered or cancelled from outside
            request = 0;
        }
        keys.swap(r.keys);
    }
    if (!model) {
        keyboards->Close();
        return false;
    }
    // The physical keyboards, read while the keyboard is open (in VR no window of the app has
    // the keyboard focus).
    {
        const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count();
        for (const FrameXr::Input::KeyAction& a : keyboards->Poll(now)) {
            keys.push_back(FromKeyAction(a));
        }
    }
    std::optional<Swkbd::Result> result;
    for (const KeyEvent& k : keys) {
        if (k.is_text) {
            model->InsertText(k.text);
            continue;
        }
        switch (k.key) {
        case GameKeyboardKey::Backspace:
            model->Backspace();
            break;
        case GameKeyboardKey::Delete:
            model->DeleteForward();
            break;
        case GameKeyboardKey::Left:
            model->MoveCaret(-1);
            break;
        case GameKeyboardKey::Right:
            model->MoveCaret(1);
            break;
        case GameKeyboardKey::Home:
            model->CaretHome();
            break;
        case GameKeyboardKey::End:
            model->CaretEnd();
            break;
        case GameKeyboardKey::Enter:
            result = model->Enter();
            break;
        case GameKeyboardKey::NewLine:
            model->NewLine();
            break;
        case GameKeyboardKey::Escape:
            result = model->Escape();
            break;
        }
        if (result) {
            break;
        }
    }
    if (result) {
        Finish(*result);
        return false;
    }
    return true;
}

void SwkbdPanel::Finish(const Swkbd::Result& result) {
    VR_LOG_INFO("menu: game keyboard: closed with button %d (%zu characters)",
                static_cast<int>(result.button), Swkbd::FromUtf8(result.text).size());
    auto done = TakeDone(request);
    model.reset();
    request = 0;
    if (done) {
        done({true, result.text, result.button});
    }
}

void SwkbdPanel::Place(const Fx::Posef& at, float width) {
    pose = at;
    width_m = width;
    pad_key = -1;
    pad_a = pad_b = true; // held from the menu
    posted_any = false;
    place_seq = posted + 1;
}

void SwkbdPanel::Frame(const Fx::InputFrame& in, bool have_input, int64_t now_ns, Output* out,
                       const Input::MenuPad& gamepad) {
    if (!model) {
        return;
    }
    const float dt =
        last_ns ? std::min(0.1f, static_cast<float>(now_ns - last_ns) * 1e-9f) : 0.0f;
    last_ns = now_ns;

    // ---- The beams ----
    const Fx::PanelQuad quad{pose, width_m, Height(), true};
    std::array<Fx::QuadHit, 2> hit{};
    std::array<bool, 2> edge{};
    for (int h = 0; h < 2; h++) {
        const auto& hand = in.hand[static_cast<std::size_t>(h)];
        const bool down = have_input && hand.trigger > (trigger_down[h] ? kLetGo : kPress);
        edge[h] = down && !trigger_down[h];
        trigger_down[h] = down;
        if (have_input && hand.active) {
            hit[h] = Fx::IntersectQuad(Fx::RayFromPose(hand.aim), quad);
        }
        if (edge[h] && hit[h].in_bounds) {
            active_hand = h;
        }
    }
    out->active_hand = active_hand;
    int p = -1;
    if (press_hand >= 0) {
        p = press_hand;
    } else if (hit[active_hand].in_bounds) {
        p = active_hand;
    } else if (hit[1 - active_hand].in_bounds) {
        p = 1 - active_hand;
    }
    hover = -1;
    if (p >= 0 && hit[p].in_bounds) {
        hover = model->KeyAt(hit[p].u * Swkbd::kPanelW, hit[p].v * Swkbd::kPanelH);
        out->ends[static_cast<std::size_t>(p)] = hit[p].point_world;
    }
    const bool a = have_input && in.a;
    const bool a_edge = a && !a_down;
    a_down = a;
    const bool b = have_input && in.b;
    bool b_edge = b && !b_down;
    b_down = b;

    // ---- The gamepads: a key of theirs instead of the beam's (menu_pad.h) ----
    std::optional<Swkbd::Result> result;
    {
        using FrameXr::Menu::Focus::Dir;
        const Dir held = gamepad.up      ? Dir::Up
                         : gamepad.down  ? Dir::Down
                         : gamepad.left  ? Dir::Left
                         : gamepad.right ? Dir::Right
                                         : Dir::None;
        const Dir dir = pad_dir.Update(have_input && press_hand < 0, held, gamepad.stick[0][0],
                                       gamepad.stick[0][1], now_ns);
        const bool press = have_input && gamepad.accept && !pad_a;
        pad_a = gamepad.accept;
        b_edge = b_edge || (have_input && gamepad.back && !pad_b);
        pad_b = gamepad.back;
        const float x = p >= 0 ? hit[p].u : 0.0f, y = p >= 0 ? hit[p].v : 0.0f;
        std::vector<FrameXr::Menu::MenuLayout::Hit> keys;
        for (const auto& key : model->GetLayout().keys) {
            keys.push_back({{key.r.x0, key.r.y0, key.r.x1, key.r.y1},
                            {FrameXr::Menu::Id::HostItem, static_cast<int>(keys.size())}});
        }
        if (dir != Dir::None || press) {
            pad_beam_x = x;
            pad_beam_y = y;
        }
        if (edge[0] || edge[1] || a_edge ||
            std::hypot(x - pad_beam_x, y - pad_beam_y) > 0.04f) { // the beam points again
            pad_key = -1;
        } else if (pad_key < 0 || pad_key >= static_cast<int>(keys.size())) {
            if (dir != Dir::None || press) { // the first press shows it
                pad_key = PadNearest(keys, Swkbd::kPanelW * 0.5f, Swkbd::kPanelH * 0.55f);
            }
        } else if (dir != Dir::None) {
            if (const int next = PadStep(keys, keys[static_cast<std::size_t>(pad_key)], dir, -1); next >= 0) {
                pad_key = next;
            }
        } else if (press) {
            result = model->Press(pad_key);
            pad_key = std::min(pad_key, static_cast<int>(model->GetLayout().keys.size()) - 1);
        }
        if (pad_key >= 0) {
            hover = pad_key;
        }
    }

    // ---- Keys type on the press, the buttons answer on the release ----
    const auto kind_of = [&](int i) {
        return model->GetLayout().keys[static_cast<std::size_t>(i)].kind;
    };
    if (press_hand < 0 && p >= 0 && (edge[p] || a_edge) && hover >= 0) {
        press_hand = p;
        pressed = hover;
        repeat_s = 0.0f;
        if (kind_of(pressed) != Swkbd::KeyKind::Button) {
            const Swkbd::KeyKind kind = kind_of(pressed);
            model->Press(pressed); // a key's place may move (Shift, the pages): keep the index
            if (pressed >= static_cast<int>(model->GetLayout().keys.size()) ||
                kind_of(pressed) != kind) {
                pressed = -1;
            }
        }
    }
    if (press_hand >= 0) {
        const bool held = trigger_down[press_hand] || a_down;
        if (held && pressed >= 0 && kind_of(pressed) == Swkbd::KeyKind::Backspace &&
            hover == pressed) {
            repeat_s += dt;
            while (repeat_s >= kRepeatFirst) {
                model->Backspace();
                repeat_s -= kRepeatEvery;
            }
        }
        if (!held) {
            if (pressed >= 0 && hover == pressed && kind_of(pressed) == Swkbd::KeyKind::Button) {
                result = model->Press(pressed);
                if (!result && !model->Error().empty()) { // the text isn't taken: why (the tests')
                    VR_LOG_INFO("menu: game keyboard: \"%s\" not taken: %s",
                                Swkbd::ToUtf8(model->Text()).c_str(), model->Error().c_str());
                }
            }
            pressed = -1;
            press_hand = -1;
        }
    }
    if (b_edge) {
        model->Backspace();
    }
    if (result) {
        Finish(*result);
        return;
    }

    // ---- A redraw when anything changed; the newest drawing ----
    if (!posted_any || model->Revision() != posted_rev || hover != posted_hover ||
        pressed != posted_pressed) {
        posted_any = true;
        posted_rev = model->Revision();
        posted_hover = hover;
        posted_pressed = pressed;
        {
            std::scoped_lock lock{shared->mutex};
            shared->job = true;
            shared->job_seq = ++posted;
            shared->job_model = *model;
            shared->job_hover = hover;
            shared->job_pressed = pressed;
        }
        shared->cv.notify_one();
    }
    {
        std::scoped_lock lock{shared->mutex};
        if (shared->done_seq != uploaded && !shared->pixels.empty()) {
            uploaded = shared->done_seq;
            front.swap(shared->pixels);
            out->pixels = front.data();
        }
    }
    // The image is the menu's: show it only once a drawing of this placing is in it.
    out->ready = uploaded >= place_seq;
    LogPlaces();
}

// PSXR_MENU_PLACES=1 (test aid): each key's place on the panel (dp from its top left), once each
// time the layout changes (the page, Shift), for scripted beams in mock runs.
void SwkbdPanel::LogPlaces() {
    static const bool wanted = std::getenv("PSXR_MENU_PLACES") != nullptr;
    if (!wanted || !model) {
        return;
    }
    char page[64];
    std::snprintf(page, sizeof page, "kbd/%d/%d/%zu", static_cast<int>(model->GetPage()),
                  static_cast<int>(model->GetShift()), model->GetLayout().keys.size());
    if (places_logged == page) {
        return;
    }
    places_logged = page;
    const auto& keys = model->GetLayout().keys;
    for (std::size_t i = 0; i < keys.size(); i++) {
        const Swkbd::Rect& r = keys[i].r;
        VR_LOG_INFO("menu: places %s: 900,%zu \"%s\" at %.0f,%.0f (%.0f-%.0f, %.0f-%.0f)", page, i,
                    KeyName(keys[i], model->GetSpec()).c_str(), r.Cx(), r.Cy(), r.x0, r.x1, r.y0,
                    r.y1);
    }
}

void SwkbdPanel::Worker() {
    FrameXr::Menu::Kit kit(px_per_dp);
    frame_xr::ui::Canvas canvas;
    while (true) {
        std::optional<Swkbd::Model> m;
        int h, pr;
        uint64_t seq;
        {
            std::unique_lock lock{shared->mutex};
            shared->cv.wait(lock, [this] { return shared->quit || shared->job; });
            if (shared->quit) {
                return;
            }
            shared->job = false;
            seq = shared->job_seq;
            m = std::move(shared->job_model);
            h = shared->job_hover;
            pr = shared->job_pressed;
        }
        if (!m) {
            continue;
        }
        canvas.Init(tex_w, tex_h);
        kit.Begin(canvas);
        Swkbd::Draw(kit, *m, h, pr);
        std::scoped_lock lock{shared->mutex};
        shared->pixels.swap(canvas.px);
        shared->done_seq = seq;
    }
}

} // namespace PSXR::VR::SharedMenu
