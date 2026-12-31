// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/stereo/immersive_window.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "vr/settings_keys.h"

namespace PSXR::VR::ImmersiveWindow {

namespace {

namespace Fx = FrameXr::Input;
namespace L = FrameXr::Immersive::Layout;

/// The widest half width the PS2 draws (CameraDriver.cpp kWidestTan).
constexpr float kWidestTan = 1.6f;
/// Eyes less than 0.16 degrees apart look the same way (the cosine of half of that): a runtime's rounding.
constexpr float kSameWay = 0.999999f;
/// The most an eye's picture opens to one side (tangent, 76 degrees).
constexpr float kWidestSide = 4.0f;

float Number(const SettingsStore& settings, const std::string& game, const char* key, double fallback) {
    const double v = DoubleFor(settings, game, key, fallback);
    return static_cast<float>(std::isfinite(v) ? v : fallback);
}

Fx::Quatf ToFx(const XrQuaternionf& q) {
    return {q.x, q.y, q.z, q.w};
}

/// The head's turn from both eyes': between them (canted displays turn each its own way).
Fx::Quatf Between(const Fx::Quatf& a, Fx::Quatf b) {
    if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.0f) {
        b = {-b.x, -b.y, -b.z, -b.w};
    }
    return Fx::Normalized({a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w});
}

} // namespace

float PitchSetting(const SettingsStore& settings, const std::string& game) {
    L::Placement p;
    p.pitch_deg = Number(settings, game, Keys::kImmersivePitch, Keys::kImmersivePitchDefault);
    return L::Clamped(p).pitch_deg;
}

L::LensOffset OffsetSetting(const SettingsStore& settings) {
    return L::ClampedOffset({static_cast<float>(settings.GetDouble(Keys::kImmersiveOffsetX, 0.0)),
                             static_cast<float>(settings.GetDouble(Keys::kImmersiveOffsetY, 0.0))});
}

void WriteOffset(SettingsStore& settings, const L::LensOffset& offset) {
    settings.Set(Keys::kImmersiveOffsetX, static_cast<double>(offset.right_deg));
    settings.Set(Keys::kImmersiveOffsetY, static_cast<double>(offset.up_deg));
}

bool OffsetSet(const L::LensOffset& offset) {
    return std::abs(offset.right_deg) >= 0.05f || std::abs(offset.up_deg) >= 0.05f;
}

std::string OffsetText(const L::LensOffset& offset) {
    std::string s;
    const auto part = [&s](float v, const char* plus, const char* minus) {
        if (std::abs(v) < 0.05f) {
            return;
        }
        char text[32];
        std::snprintf(text, sizeof text, "%s %.1f\u00b0", v > 0 ? plus : minus, std::abs(v));
        s += (s.empty() ? "" : ", ") + std::string(text);
    };
    part(offset.right_deg, "Right", "Left");
    part(offset.up_deg, "Up", "Down");
    return s.empty() ? "None" : s;
}

int DepthSetting(const SettingsStore& settings, const std::string& game) {
    SettingValue v;
    const auto own = [&](const char* key) {
        return !game.empty() && settings.Get(PerGameKey(key, game), &v);
    };
    const auto percent = [&](const char* key, int fallback) {
        return static_cast<uint32_t>(std::lround(std::clamp(Number(settings, game, key, fallback), 0.0f, 100.0f)));
    };
    return static_cast<int>(L::NaturalDepthPercent(
        own(Keys::kImmersiveDepth), percent(Keys::kImmersiveDepth, Keys::kImmersiveDepthDefault),
        own(Keys::kThreeDDepth), percent(Keys::kThreeDDepth, Keys::kThreeDDepthDefault)));
}

L::ViewFov ViewOf(const XrView eyes[2], float* half_ipd) {
    const Fx::Quatf to_head =
        Fx::Conjugate(Between(ToFx(eyes[0].pose.orientation), ToFx(eyes[1].pose.orientation)));
    const auto eye = [&](const XrView& v) {
        const Fx::Vec3f f =
            Fx::Rotate(to_head, Fx::Rotate(ToFx(v.pose.orientation), Fx::Vec3f{0.0f, 0.0f, -1.0f}));
        L::EyeFov e{v.fov.angleLeft, v.fov.angleRight, v.fov.angleUp, v.fov.angleDown};
        e.yaw = std::atan2(-f.x, -f.z);
        e.pitch = std::atan2(f.y, std::hypot(f.x, f.z));
        return e;
    };
    if (half_ipd) {
        const XrVector3f &a = eyes[0].pose.position, &b = eyes[1].pose.position;
        *half_ipd = 0.5f * std::hypot(b.x - a.x, b.y - a.y, b.z - a.z);
    }
    return L::BothEyes(eye(eyes[0]), eye(eyes[1]));
}

XrQuaternionf HeadTurn(const XrView eyes[2]) {
    const Fx::Quatf q = Between(ToFx(eyes[0].pose.orientation), ToFx(eyes[1].pose.orientation));
    return {q.x, q.y, q.z, q.w};
}

XrQuaternionf Turn(const L::ViewFov& view, float pitch_deg, const L::LensOffset& offset) {
    L::HeadLocked h;
    h.pitch_rad = L::ViewMiddlePitch(view) + (pitch_deg + offset.up_deg) * L::kDegToRad;
    h.yaw_rad = -offset.right_deg * L::kDegToRad;
    const Fx::Quatf q = L::QuadRotation(h);
    return {q.x, q.y, q.z, q.w};
}

void MakeParallel(CoreFrame::EyeView eyes[2]) {
    float dot = 0.0f;
    for (int i = 0; i < 4; i++) {
        dot += eyes[0].orientation[i] * eyes[1].orientation[i];
    }
    if (std::abs(dot) > kSameWay) {
        return;
    }
    const auto turn_of = [&](int e) {
        const float* o = eyes[e].orientation;
        return Fx::Quatf{o[0], o[1], o[2], o[3]};
    };
    const Fx::Quatf head = Between(turn_of(0), turn_of(1));
    const Fx::Quatf to_head = Fx::Conjugate(head);
    for (int e = 0; e < 2; e++) {
        CoreFrame::EyeView& eye = eyes[e];
        const Fx::Quatf by = Fx::Multiply(to_head, turn_of(e));
        const float* t = eye.fov_tan; // left, right, up, down
        float widest[4] = {-kWidestSide, -kWidestSide, -kWidestSide, -kWidestSide};
        for (const float x : {-t[0], t[1]}) {
            for (const float y : {-t[3], t[2]}) {
                const Fx::Vec3f d = Fx::Rotate(by, Fx::Vec3f{x, y, -1.0f});
                const float ahead = std::max(-d.z, 1e-3f);
                const float side[4] = {-d.x / ahead, d.x / ahead, d.y / ahead, -d.y / ahead};
                for (int i = 0; i < 4; i++) {
                    widest[i] = std::max(widest[i], side[i]);
                }
            }
        }
        for (int i = 0; i < 4; i++) {
            eye.fov_tan[i] = std::min(widest[i], kWidestSide);
        }
        eye.orientation[0] = head.x;
        eye.orientation[1] = head.y;
        eye.orientation[2] = head.z;
        eye.orientation[3] = head.w;
    }
}

void Apply(const EyesChange& change, CoreFrame::EyeView eyes[2]) {
    if (change.None()) {
        return;
    }
    const auto turn_of = [&](int e) {
        const float* o = eyes[e].orientation;
        return Fx::Quatf{o[0], o[1], o[2], o[3]};
    };
    const Fx::Quatf head = Between(turn_of(0), turn_of(1));
    // The turn as seen from LOCAL space.
    const Fx::Quatf by = Fx::Multiply(Fx::Multiply(head, ToFx(change.turn)), Fx::Conjugate(head));
    float half[3], middle[3];
    for (int i = 0; i < 3; i++) {
        half[i] = 0.5f * (eyes[1].position[i] - eyes[0].position[i]);
        middle[i] = 0.5f * (eyes[1].position[i] + eyes[0].position[i]);
    }
    const Fx::Vec3f side = Fx::Rotate(by, Fx::Vec3f{half[0], half[1], half[2]});
    const float across[3] = {side.x * change.depth, side.y * change.depth, side.z * change.depth};
    for (int e = 0; e < 2; e++) {
        const Fx::Quatf q = Fx::Normalized(Fx::Multiply(by, turn_of(e)));
        eyes[e].orientation[0] = q.x;
        eyes[e].orientation[1] = q.y;
        eyes[e].orientation[2] = q.z;
        eyes[e].orientation[3] = q.w;
        for (int i = 0; i < 3; i++) {
            eyes[e].position[i] = middle[i] + (e == 0 ? -across[i] : across[i]);
        }
    }
}

L::Filled Fill(float lens, const L::ViewFov& view, float pitch_deg, int scale_y) {
    L::Filled f;
    f.scale_y = L::ScalePercent(scale_y);
    if (!(lens > 0.0f) || !std::isfinite(lens)) {
        f.covers = false;
        return f;
    }
    const float pitch = L::ViewMiddlePitch(view) + pitch_deg * L::kDegToRad;
    const L::Cover cover = L::DefaultCover(view, pitch, 0.0f);
    const float target = std::min(L::kFillAcrossShare * cover.tan_x, kWidestTan);
    // The largest step up to kFillScalePercent that isn't too wide at size 1; the size does the rest.
    f.scale_x = -L::kMaxScalePercent;
    for (int s = -L::kMaxScalePercent; s <= L::kFillScalePercent; s += L::kScaleStepPercent) {
        if (lens * L::ScaleFactor(s) <= target) {
            f.scale_x = s;
        }
    }
    const float exact = target / (lens * L::ScaleFactor(f.scale_x));
    f.size = std::clamp(exact, L::kMinSize, L::kMaxSize);
    f.covers = std::abs(f.size - exact) < 1e-3f;
    return f;
}

} // namespace PSXR::VR::ImmersiveWindow
