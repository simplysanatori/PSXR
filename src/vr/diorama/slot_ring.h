// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR diorama: which of LayerIntake's slots the core writes and which one the headset shows,
// without Vulkan (tests/slot_ring_test.cpp). The rules:
//   - the headset shows the newest set the GPU has finished, and only ever goes forward. Until
//     2026-12-22 it looked at the newest one alone: with a busy GPU (Fast Forward on the Frame) that
//     one was never finished, a finished one was written over, and one picture stayed for seconds;
//   - the core never writes the set on view, the one a draw still reads, the newest finished one, nor
//     one the GPU is still on;
//   - at most kMaxPending sets wait for the GPU. With that many the core's picture is left out, so
//     the queue never grows: what is on view is at most kMaxPending passes and the work between
//     them old, and the core's thread never waits.
// One lock around all of it (LayerIntake's).

#pragma once

#include <array>
#include <cstdint>

namespace PSXR::VR::Diorama {

class SlotRing {
public:
    /// On view, read by a draw, newest finished, and kMaxPending on the GPU.
    static constexpr uint32_t kMaxPending = 2;
    static constexpr uint32_t kSlots = 3 + kMaxPending;

    /// The core's thread: a slot to write, -1: none (leave this picture out). `better(i)`: slots to
    /// take first (their image is made already).
    template <typename F>
    int ForWrite(F&& better) const {
        uint32_t waiting = 0;
        for (const Slot& s : slots) {
            waiting += s.pending ? 1 : 0;
        }
        if (waiting >= kMaxPending) {
            return -1;
        }
        const int keep = NewestFinished();
        int any = -1;
        for (int i = 0; i < static_cast<int>(kSlots); i++) {
            if (slots[static_cast<std::size_t>(i)].pending || i == shown || i == held || i == keep) {
                continue;
            }
            if (better(i)) {
                return i;
            }
            if (any < 0) {
                any = i;
            }
        }
        return any;
    }
    /// The slot is being written: not to be shown, whatever it held.
    void Writing(int i) {
        At(i) = {};
    }
    /// Its work is on the GPU. `serial` only goes up.
    void Submitted(int i, uint64_t serial) {
        At(i) = {serial, true};
    }
    /// Before anything that needs the state: `done(i)` says whether the GPU finished slot i.
    template <typename F>
    void Update(F&& done) {
        for (int i = 0; i < static_cast<int>(kSlots); i++) {
            if (At(i).pending && done(i)) {
                At(i).pending = false;
            }
        }
    }
    /// The headset's thread: the slot to show now, newer than `after`; -1: none.
    int Take(uint64_t after) {
        const int newest = NewestFinished();
        if (newest >= 0 && (shown < 0 || At(newest).serial > At(shown).serial)) {
            shown = newest;
        }
        return shown >= 0 && At(shown).serial > after ? shown : -1;
    }
    /// The same without taking it.
    int Peek(uint64_t after) const {
        const int newest = NewestFinished();
        const int i = newest >= 0 ? newest : shown;
        return i >= 0 && slots[static_cast<std::size_t>(i)].serial > after ? i : -1;
    }
    /// A draw on the GPU reads the slot (-1: none does any more).
    void Hold(int i) {
        held = i;
    }
    void Reset() {
        *this = SlotRing{};
    }

private:
    struct Slot {
        uint64_t serial = 0; ///< 0: nothing to show in it
        bool pending = false;
    };
    Slot& At(int i) {
        return slots[static_cast<std::size_t>(i)];
    }
    int NewestFinished() const {
        int best = -1;
        for (int i = 0; i < static_cast<int>(kSlots); i++) {
            const Slot& s = slots[static_cast<std::size_t>(i)];
            if (!s.pending && s.serial != 0 &&
                (best < 0 || s.serial > slots[static_cast<std::size_t>(best)].serial)) {
                best = i;
            }
        }
        return best;
    }

    std::array<Slot, kSlots> slots{};
    int shown = -1, held = -1;
};

} // namespace PSXR::VR::Diorama
