// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shared_menu/menu_edit.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>

#include "frame_xr/menu/md3.h"
#include "frame_xr/ui/ui_canvas.h"
#include "vr/input/bindings.h"
#include "vr/log.h"
#include "vr/padart/pad_art.h"
#include "vr/settings_keys.h"
#include "vr/settings_store.h"

namespace PSXR::VR::SharedMenu {

namespace {

namespace In = PSXR::VR::Input;
using Menu::Id;
using In::PadTarget;

/// The chips round the drawing, as Azahar's 3DS columns (tab_menu.cpp kLeftChips): what each
/// side's lines reach, top to bottom, at most seven a column (48 dp targets). The DualShock's
/// Select and Start in the row under it (as the 3DS's); the PSP's at the foot of the right column
/// (they sit at the right, under its face buttons). The D-Pad's arms in Up, Left, Right, Down;
/// Square under Circle (its line bends between Circle and Cross), as the Controls tab's picture.
struct Sides {
    std::vector<int> left, right, under;
};
const Sides& SidesOf(In::PadFamily family) {
    using enum PadTarget;
    const auto ints = [](std::initializer_list<PadTarget> list) {
        std::vector<int> out;
        for (const PadTarget t : list) {
            out.push_back(static_cast<int>(t));
        }
        return out;
    };
    static const Sides dualshock{ints({L2, L1, Up, Left, Right, Down, L3}),
                                 ints({R2, R1, Triangle, Circle, Square, Cross, R3}),
                                 ints({Select, Start})};
    static const Sides psp{ints({L1, Up, Left, Right, Down}),
                           ints({R1, Triangle, Circle, Square, Cross, Start, Select}), {}};
    return family == In::PadFamily::Psp ? psp : dualshock;
}

/// The drawing's control for a target, and the D-Pad's arm.
struct Drawn {
    UI::PadControl control = UI::PadControl::Count;
    float arm_x = 0.0f, arm_y = 0.0f;
};
Drawn DrawnOf(PadTarget t, bool psp) {
    using C = UI::PadControl;
    switch (t) {
    case PadTarget::Cross:
        return {C::Cross};
    case PadTarget::Circle:
        return {C::Circle};
    case PadTarget::Square:
        return {C::Square};
    case PadTarget::Triangle:
        return {C::Triangle};
    case PadTarget::L1:
        return {psp ? C::L : C::L1};
    case PadTarget::R1:
        return {psp ? C::R : C::R1};
    case PadTarget::L2:
        return {C::L2};
    case PadTarget::R2:
        return {C::R2};
    case PadTarget::L3:
        return {C::LeftStick};
    case PadTarget::R3:
        return {C::RightStick};
    case PadTarget::Select:
        return {C::Select};
    case PadTarget::Start:
        return {C::Start};
    case PadTarget::Up:
        return {C::DPad, 0.0f, -1.0f};
    case PadTarget::Down:
        return {C::DPad, 0.0f, 1.0f};
    case PadTarget::Left:
        return {C::DPad, -1.0f, 0.0f};
    case PadTarget::Right:
        return {C::DPad, 1.0f, 0.0f};
    default:
        return {};
    }
}

/// A chip's glyph, as Azahar's DrawDsGlyph draws the 3DS's (24 dp, `bg` the button, `fg` its
/// mark): the four face buttons' shapes, the shoulders' names in a pill, the D-Pad with its arm,
/// Select and Start side by side, the one meant lit.
void DrawGlyph(Menu::Kit& kit, const Menu::Rect& b, int target, uint32_t fg, uint32_t bg,
               bool psp) {
    const float cx = b.Cx(), cy = b.Cy(), r = std::min(b.W(), b.H()) * 0.5f;
    const auto ring = [&] {
        kit.Dot(cx, cy, r, bg);
        kit.Stroke({cx - r, cy - r, cx + r, cy + r}, r, 1.2f, fg, 0.7f);
    };
    const auto pill = [&](const char* t) {
        const Menu::Rect p{cx - r, cy - r * 0.62f, cx + r, cy + r * 0.62f};
        kit.Fill(p, r * 0.3f, bg);
        kit.Stroke(p, r * 0.3f, 1.2f, fg, 0.7f);
        const float size = r * 0.95f;
        kit.TextSized(cx, cy + kit.CapHeightSized(size, true) * 0.5f, size, true, fg, t, 1);
    };
    const float s = r * 0.42f; // a face mark's half size
    switch (static_cast<PadTarget>(target)) {
    case PadTarget::Cross:
        ring();
        kit.Line(cx - s, cy - s, cx + s, cy + s, 1.6f, fg);
        kit.Line(cx - s, cy + s, cx + s, cy - s, 1.6f, fg);
        break;
    case PadTarget::Circle:
        ring();
        kit.Stroke({cx - s, cy - s, cx + s, cy + s}, s, 1.6f, fg);
        break;
    case PadTarget::Square:
        ring();
        kit.Stroke({cx - s * 0.9f, cy - s * 0.9f, cx + s * 0.9f, cy + s * 0.9f}, 0.0f, 1.6f, fg);
        break;
    case PadTarget::Triangle: {
        ring();
        const float top = cy - s * 1.05f, base = cy + s * 0.75f, half = s * 1.05f;
        kit.Line(cx, top, cx + half, base, 1.6f, fg);
        kit.Line(cx + half, base, cx - half, base, 1.6f, fg);
        kit.Line(cx - half, base, cx, top, 1.6f, fg);
        break;
    }
    case PadTarget::L1:
        pill(psp ? "L" : "L1");
        break;
    case PadTarget::R1:
        pill(psp ? "R" : "R1");
        break;
    case PadTarget::L2:
        pill("L2");
        break;
    case PadTarget::R2:
        pill("R2");
        break;
    case PadTarget::L3:
        pill("L3");
        break;
    case PadTarget::R3:
        pill("R3");
        break;
    case PadTarget::Up:
    case PadTarget::Down:
    case PadTarget::Left:
    case PadTarget::Right: {
        const Drawn d = DrawnOf(static_cast<PadTarget>(target), psp);
        const float arm = r * 0.36f;
        kit.Fill({cx - r, cy - arm, cx + r, cy + arm}, arm * 0.5f, bg);
        kit.Fill({cx - arm, cy - r, cx + arm, cy + r}, arm * 0.5f, bg);
        kit.Dot(cx + d.arm_x * r * 0.66f, cy + d.arm_y * r * 0.66f, r * 0.26f, fg);
        break;
    }
    case PadTarget::Select:
    case PadTarget::Start: {
        const float br = r * 0.38f, dx = r * 0.5f;
        const bool start = static_cast<PadTarget>(target) == PadTarget::Start;
        kit.Dot(cx - dx, cy, br, start ? bg : fg);
        kit.Dot(cx + dx, cy, br, start ? fg : bg);
        break;
    }
    default:
        break;
    }
}

const char* DeviceName(In::Profile profile) {
    return profile == In::Profile::Frame ? "Frame Controllers" : "Quest Controllers"; // draft
}

} // namespace

In::ControllerState ControllersOf(const FrameXr::Input::InputFrame& f, UI::Profile profile) {
    In::ControllerState cs;
    const auto hand = [](const FrameXr::Input::HandInput& h, In::HandState& out) {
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

// MenuPanel::BeginEdit: the running game's controller, its table as the scope has it.
void EditControls::Begin(const SettingsStore& store, const HostState& host, int scope) {
    if (host.game.empty() || host.console == UI::Console::None) {
        return;
    }
    editing = true;
    profile = Controls::ToInput(host.profile);
    console = host.console;
    family = Controls::FamilyOf(host.console);
    game = host.game;
    own = scope == 1;
    edit.SetShareButtons(store.GetBool(Keys::kShareButtons, Keys::kShareButtonsDefault));
    edit.Begin(profile, family, Read(store));
    rev++;
    VR_LOG_INFO("menu: Edit Controls: %s, %s", family == In::PadFamily::Psp ? "PSP" : "DualShock",
                own ? "this game" : "global");
}

void EditControls::Done() {
    if (!editing) {
        return;
    }
    edit.Cancel();
    editing = false;
    chips_logged.clear();
    rev++;
    VR_LOG_INFO("menu: Edit Controls: Done");
}

void EditControls::Back() {
    Done();
}

In::Bindings EditControls::Read(const SettingsStore& store) const {
    // Global: the global table (a game's own one is not edited there); Per-Game: the game's own,
    // else the global one it starts from.
    return In::ReadBindings(store, profile, family, own ? game : std::string()).bindings;
}

// MenuPanel::EditChanged: the table as it is now goes to the store at once (the game's pad, the
// Qt page and the Controls tab's picture read it there). Per-Game: the game gets its own tables
// first (a copy of the global ones, as the Qt page's Per-Game does).
void EditControls::Write(SettingsStore& store, const char* what) {
    if (own && !In::HasOwnBindings(store, game)) {
        In::SetOwnBindings(store, true, game);
    }
    In::WriteBindings(store, profile, family, edit.GetBindings(), own, game);
    rev++;
    VR_LOG_INFO("menu: Edit Controls: %s (%s)", what, own ? "this game" : "global");
}

bool EditControls::Click(Menu::Target t, SettingsStore& store, const HostState& host, int scope) {
    switch (t.id) {
    case Id::EditControls:
        Begin(store, host, scope);
        return true;
    case Id::TabButton:
        Done();
        return false; // the tab changes as well
    default:
        break;
    }
    if (!editing) {
        return false;
    }
    switch (t.id) {
    case Id::RemapChip: {
        const auto target = static_cast<PadTarget>(t.index);
        if (edit.GetListening() == target) { // pressed again: it stops listening
            edit.Cancel();
        } else {
            // From the store as it is now (the Qt page may have changed it), Share Buttons too.
            edit.SetShareButtons(store.GetBool(Keys::kShareButtons, Keys::kShareButtonsDefault));
            edit.Begin(profile, family, Read(store));
            edit.Choose(target);
            if (edit.IsListening()) {
                VR_LOG_INFO("menu: Edit Controls: %s listens", In::GetTargetName(family, target));
            }
        }
        rev++;
        return true;
    }
    case Id::RemapCancel:
        if (edit.Cancel() != In::ControlsEdit::Event::None) {
            VR_LOG_INFO("menu: Edit Controls: Cancel");
        }
        rev++;
        return true;
    case Id::RemapReset:
        edit.Cancel();
        if (own && !In::HasOwnBindings(store, game)) {
            In::SetOwnBindings(store, true, game);
        }
        In::ResetBindings(store, profile, family, own, game);
        edit.Begin(profile, family, Read(store));
        rev++;
        VR_LOG_INFO("menu: Edit Controls: Reset to Default (%s)", own ? "this game" : "global");
        return true;
    case Id::RemapDone:
        Done();
        return true;
    case Id::ShareButtons: { // global, as Azahar's vr_share_buttons
        const bool on = !store.GetBool(Keys::kShareButtons, Keys::kShareButtonsDefault);
        store.Set(Keys::kShareButtons, on);
        edit.SetShareButtons(on);
        VR_LOG_INFO("menu: Share Buttons: %s", on ? "On" : "Off");
        return true;
    }
    case Id::EditDevice: // the one device: chosen already
        return true;
    default:
        return false;
    }
}

// MenuPanel::EditInput: the chip that listens takes the next press of what can be given
// (bindings.h GetListenable): every button but the grips and the modifier, B and the triggers
// too (PSXR's tables give them Circle, L2 and R2); on Cancel, the beam's trigger or A cancels.
void EditControls::Frame(SettingsStore& store, const HostState& host,
                         const FrameXr::Input::InputFrame& in, bool have_input, float dt,
                         bool on_cancel) {
    if (!Listening()) {
        return;
    }
    const PadTarget target = edit.GetListening();
    const In::ControllerState cs =
        have_input ? ControllersOf(in, host.profile) : In::ControllerState{};
    const In::ControlsEdit::Event e = edit.Update(cs, dt, on_cancel);
    if (e == In::ControlsEdit::Event::Changed) {
        edit.TakeChanges();
        const std::string what =
            std::string(In::GetTargetName(family, target)) + " = " +
            In::DescribeBinding(profile, family, target,
                                edit.GetBindings()[target]);
        Write(store, what.c_str());
    } else if (e == In::ControlsEdit::Event::Cancelled) {
        rev++;
        VR_LOG_INFO("menu: Edit Controls: %s stopped listening", In::GetTargetName(family, target));
    }
}

void EditControls::Fill(const SettingsStore& store, const HostState& host, Menu::MenuModel& model,
                        Menu::MenuView& view) {
    if (editing && (host.game != game || host.console != console ||
                    Controls::ToInput(host.profile) != profile)) {
        Done(); // the game went, or another one runs
    }
    model.share_buttons = store.GetBool(Keys::kShareButtons, Keys::kShareButtonsDefault);
    model.edit_pad = {};
    model.devices = {};
    if (editing) {
        const Sides& sides = SidesOf(family);
        model.edit_pad.left = sides.left;
        model.edit_pad.right = sides.right;
        model.edit_pad.under = sides.under;
        // What drives each chip now, from the store (the Qt page's changes show at once); while
        // a chip listens, the table it listens with is the store's as it began.
        const In::Bindings b = Read(store);
        model.edit_pad.text.resize(In::NUM_PAD_TARGETS);
        for (const PadTarget t : In::GetTargets(family)) {
            const std::string text =
                In::DescribeBinding(profile, family, t, b[t]);
            model.edit_pad.text[static_cast<std::size_t>(t)] = text == "None" ? std::string() : text;
        }
        // PSXR_MENU_PLACES (test aid): the chips as shown, at each change (the Qt page's too).
        static const bool wanted = std::getenv("PSXR_MENU_PLACES") != nullptr;
        if (wanted) {
            std::string all;
            for (const PadTarget t : In::GetTargets(family)) {
                const std::string& text = model.edit_pad.text[static_cast<std::size_t>(t)];
                all += (all.empty() ? "" : "|") + std::string(In::GetTargetName(family, t)) + "=" +
                       (text.empty() ? "None" : text);
            }
            if (all != chips_logged) {
                chips_logged = all;
                VR_LOG_INFO("menu: Edit Controls chips (%s): %s", own ? "this game" : "global",
                            all.c_str());
            }
        }
        Menu::EditDevice d;
        d.key = "frame";
        d.name = DeviceName(profile);
        model.devices.list.push_back(std::move(d));
        model.devices.selected = 0;
    }
    view.remap.editing = editing;
    view.remap.listening = Listening() ? static_cast<int>(edit.GetListening()) : -1;
    view.remap.step = 0;
    view.remap.countdown = Listening() ? edit.GetCountdown() : 0;
    view.remap.rev = rev;
}

std::string EditControls::PageKey() const {
    char key[32];
    std::snprintf(key, sizeof key, "/e%d.%d", editing ? 1 : 0,
                  Listening() ? static_cast<int>(edit.GetListening()) : -1);
    return key;
}

std::string EditControls::PlaceName(const Menu::Target& t, const Menu::MenuModel& model) const {
    if (t.id == Id::RemapChip && t.index >= 0) {
        return std::string("Chip ") + In::GetTargetName(family, static_cast<PadTarget>(t.index));
    }
    if (t.id == Id::EditDevice && t.index >= 0 &&
        t.index < static_cast<int>(model.devices.list.size())) {
        return "Device " + model.devices.list[static_cast<std::size_t>(t.index)].name;
    }
    return {};
}

void SetEditPadArt(Menu::TabMenu& menu, frame_xr::ui::Canvas& canvas,
                   const Controls::PadPicture& pad) {
    Menu::TabMenu::EditPadDraw d;
    d.place = [&pad](const Menu::Rect& room) { return UI::PadDrawingBox(room, pad.kind); };
    d.anchor = [&pad](const Menu::Rect& box, int target) {
        const Drawn dr = DrawnOf(static_cast<PadTarget>(target), pad.kind == UI::PadKind::Psp);
        return UI::PadControlPoint(box, pad.kind, dr.control, dr.arm_x, dr.arm_y);
    };
    d.draw = [&canvas, &pad](Menu::Kit& kit, const Menu::Rect& box, int lit,
                             const std::vector<Menu::TabMenu::EditPadEnd>& ends) {
        const bool psp = pad.kind == UI::PadKind::Psp;
        const auto& under = SidesOf(psp ? In::PadFamily::Psp : In::PadFamily::DualShock).under;
        std::vector<UI::PadLink> links;
        for (const Menu::TabMenu::EditPadEnd& e : ends) {
            const Drawn dr = DrawnOf(static_cast<PadTarget>(e.target), psp);
            if (dr.control == UI::PadControl::Count) {
                continue;
            }
            UI::PadLink l;
            l.control = dr.control;
            l.x = e.x;
            l.y = e.y;
            l.arm_x = dr.arm_x;
            l.arm_y = dr.arm_y;
            l.lit = e.target == lit;
            l.straight = std::find(under.begin(), under.end(), e.target) != under.end();
            links.push_back(l);
        }
        UI::DrawPadLinks(&kit, &canvas, box, pad.kind, links);
    };
    d.glyph = [&pad](Menu::Kit& kit, const Menu::Rect& r, int target, uint32_t fg, uint32_t bg) {
        DrawGlyph(kit, r, target, fg, bg, pad.kind == UI::PadKind::Psp);
    };
    menu.SetEditPad(std::move(d));
}

} // namespace PSXR::VR::SharedMenu
