// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/dynamic_res_timer.h"

#include <array>
#include <mutex>
#include <vector>

#include "vr/dynamic_res.h"
#include "vr/log.h"

namespace PSXR::VR::DynamicRes {

namespace {

constexpr uint32_t kSlots = 256; // submits in flight, a begin and an end timestamp each

struct Slot {
    VkCommandBuffer begin = VK_NULL_HANDLE, end = VK_NULL_HANDLE;
    uint64_t frame = 0;
    bool pending = false;
};

struct Timer {
    std::mutex mutex;
    VkDevice device = VK_NULL_HANDLE;
    uint32_t family = 0;
    PFN_vkGetDeviceProcAddr gdpa = nullptr;
    uint64_t mask = ~0ull;
    double period_ns = 1.0;
    bool made = false, failed = false;

    PFN_vkCreateQueryPool CreateQueryPool = nullptr;
    PFN_vkDestroyQueryPool DestroyQueryPool = nullptr;
    PFN_vkCreateCommandPool CreateCommandPool = nullptr;
    PFN_vkDestroyCommandPool DestroyCommandPool = nullptr;
    PFN_vkAllocateCommandBuffers AllocateCommandBuffers = nullptr;
    PFN_vkBeginCommandBuffer BeginCommandBuffer = nullptr;
    PFN_vkEndCommandBuffer EndCommandBuffer = nullptr;
    PFN_vkCmdResetQueryPool CmdResetQueryPool = nullptr;
    PFN_vkCmdWriteTimestamp CmdWriteTimestamp = nullptr;
    PFN_vkGetQueryPoolResults GetQueryPoolResults = nullptr;
    PFN_vkQueueWaitIdle QueueWaitIdle = nullptr;

    VkQueryPool queries = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    std::array<Slot, kSlots> slots{};
    uint32_t head = 0;   ///< the next slot to use
    uint32_t oldest = 0; ///< the oldest pending slot
    uint32_t in_flight = 0;
    bool group = false; ///< a frame is being summed
    uint64_t group_frame = 0;
    double group_ms = 0.0;
    uint32_t skipped = 0;
};

Timer g;

template <typename T>
bool Load(T& fn, const char* name) {
    fn = reinterpret_cast<T>(g.gdpa(g.device, name));
    return fn != nullptr;
}

// Under g.mutex.
bool Make() {
    if (g.made || g.failed || !g.device) {
        return g.made;
    }
    g.failed = true;
    if (!Load(g.CreateQueryPool, "vkCreateQueryPool") || !Load(g.DestroyQueryPool, "vkDestroyQueryPool") ||
        !Load(g.CreateCommandPool, "vkCreateCommandPool") ||
        !Load(g.DestroyCommandPool, "vkDestroyCommandPool") ||
        !Load(g.AllocateCommandBuffers, "vkAllocateCommandBuffers") ||
        !Load(g.BeginCommandBuffer, "vkBeginCommandBuffer") || !Load(g.EndCommandBuffer, "vkEndCommandBuffer") ||
        !Load(g.CmdResetQueryPool, "vkCmdResetQueryPool") || !Load(g.CmdWriteTimestamp, "vkCmdWriteTimestamp") ||
        !Load(g.GetQueryPoolResults, "vkGetQueryPoolResults") || !Load(g.QueueWaitIdle, "vkQueueWaitIdle")) {
        VR_LOG_ERROR("dynres: the GPU timer's Vulkan calls are missing: no game GPU time");
        return false;
    }
    VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qi.queryCount = kSlots * 2;
    if (g.CreateQueryPool(g.device, &qi, nullptr, &g.queries) != VK_SUCCESS) {
        VR_LOG_ERROR("dynres: no timestamp query pool: no game GPU time");
        return false;
    }
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.queueFamilyIndex = g.family;
    if (g.CreateCommandPool(g.device, &pi, nullptr, &g.pool) != VK_SUCCESS) {
        g.DestroyQueryPool(g.device, g.queries, nullptr);
        g.queries = VK_NULL_HANDLE;
        VR_LOG_ERROR("dynres: no command pool for the GPU timer: no game GPU time");
        return false;
    }
    std::vector<VkCommandBuffer> cbs(kSlots * 2);
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = g.pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = kSlots * 2;
    if (g.AllocateCommandBuffers(g.device, &ai, cbs.data()) != VK_SUCCESS) {
        g.DestroyCommandPool(g.device, g.pool, nullptr);
        g.DestroyQueryPool(g.device, g.queries, nullptr);
        g.pool = VK_NULL_HANDLE;
        g.queries = VK_NULL_HANDLE;
        VR_LOG_ERROR("dynres: no command buffers for the GPU timer: no game GPU time");
        return false;
    }
    // Recorded once: a slot's begin resets its two queries and writes the first, its end the
    // second. Submitted again only after both were read (Poll), simultaneous use all the same.
    // Both at the bottom of the pipe: the first is written once the work before it on the queue
    // (the XR pass, the last frame) is done, so the time is what this submit's work adds.
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
    for (uint32_t i = 0; i < kSlots; i++) {
        Slot& s = g.slots[i];
        s = {};
        s.begin = cbs[i * 2];
        s.end = cbs[i * 2 + 1];
        g.BeginCommandBuffer(s.begin, &bi);
        g.CmdResetQueryPool(s.begin, g.queries, i * 2, 2);
        g.CmdWriteTimestamp(s.begin, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g.queries, i * 2);
        g.EndCommandBuffer(s.begin);
        g.BeginCommandBuffer(s.end, &bi);
        g.CmdWriteTimestamp(s.end, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g.queries, i * 2 + 1);
        g.EndCommandBuffer(s.end);
    }
    g.head = g.oldest = g.in_flight = 0;
    g.group = false;
    g.failed = false;
    g.made = true;
    VR_LOG_INFO("dynres: the GPU timer times the core's submits (%u in flight at most)", kSlots);
    return true;
}

// Under g.mutex: the pending slots the GPU finished, oldest first, into their frames' sums.
void Poll() {
    while (g.in_flight > 0) {
        Slot& s = g.slots[g.oldest];
        uint64_t data[4] = {};
        g.GetQueryPoolResults(g.device, g.queries, g.oldest * 2, 2, sizeof data, data, sizeof(uint64_t) * 2,
                              VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if (!data[1] || !data[3]) {
            return;
        }
        const double ms = static_cast<double>((data[2] - data[0]) & g.mask) * g.period_ns / 1e6;
        if (g.group && s.frame != g.group_frame) {
            NoteGameGpu(g.group_ms);
            g.group_ms = 0.0;
        }
        g.group = true;
        g.group_frame = s.frame;
        g.group_ms += ms;
        s.pending = false;
        g.oldest = (g.oldest + 1) % kSlots;
        g.in_flight--;
    }
}

// Under g.mutex: a free slot for this submit (nullptr: too many in flight, not timed).
Slot* Take() {
    if (!Timing() || !Make()) {
        return nullptr;
    }
    Poll();
    if (g.in_flight == kSlots) {
        g.skipped++;
        return nullptr;
    }
    return &g.slots[g.head];
}

void Taken(Slot* s) {
    s->frame = GameFrames();
    s->pending = true;
    g.head = (g.head + 1) % kSlots;
    g.in_flight++;
}

bool HasDeviceGroup(const void* next) {
    for (auto* b = static_cast<const VkBaseInStructure*>(next); b; b = b->pNext) {
        if (b->sType == VK_STRUCTURE_TYPE_DEVICE_GROUP_SUBMIT_INFO) {
            return true;
        }
    }
    return false;
}

} // namespace

void TimerDevice(VkDevice device, uint32_t family, PFN_vkGetDeviceProcAddr gdpa, uint32_t valid_bits,
                 float period_ns) {
    std::scoped_lock lock{g.mutex};
    g.device = device;
    g.family = family;
    g.gdpa = gdpa;
    g.mask = valid_bits >= 64 ? ~0ull : (valid_bits ? (1ull << valid_bits) - 1 : 0);
    g.period_ns = period_ns > 0.0f ? period_ns : 1.0;
    g.made = false;
    g.failed = valid_bits == 0 || !gdpa;
    if (g.failed) {
        VR_LOG_INFO("dynres: the shared queue has no timestamps: no game GPU time");
    }
}

void TimerDeviceGone(VkQueue queue) {
    std::scoped_lock lock{g.mutex};
    if (g.made) {
        if (g.in_flight && queue) {
            g.QueueWaitIdle(queue);
        }
        g.DestroyCommandPool(g.device, g.pool, nullptr);
        g.DestroyQueryPool(g.device, g.queries, nullptr);
    }
    g.pool = VK_NULL_HANDLE;
    g.queries = VK_NULL_HANDLE;
    g.made = false;
    g.device = VK_NULL_HANDLE;
    g.in_flight = 0;
    g.group = false;
}

VkResult TimedSubmit(PFN_vkQueueSubmit real, VkQueue queue, uint32_t count, const VkSubmitInfo* submits,
                     VkFence fence) {
    std::scoped_lock lock{g.mutex};
    int first = -1, last = -1;
    for (uint32_t i = 0; i < count; i++) {
        if (submits[i].commandBufferCount > 0) {
            if (first < 0) {
                first = static_cast<int>(i);
            }
            last = static_cast<int>(i);
        }
    }
    Slot* slot = first >= 0 && !HasDeviceGroup(submits[first].pNext) && !HasDeviceGroup(submits[last].pNext)
                     ? Take()
                     : nullptr;
    if (!slot) {
        return real(queue, count, submits, fence);
    }
    std::vector<VkSubmitInfo> infos(submits, submits + count);
    std::vector<VkCommandBuffer> a, b;
    a.push_back(slot->begin);
    a.insert(a.end(), submits[first].pCommandBuffers,
             submits[first].pCommandBuffers + submits[first].commandBufferCount);
    if (first == last) {
        a.push_back(slot->end);
    } else {
        b.assign(submits[last].pCommandBuffers, submits[last].pCommandBuffers + submits[last].commandBufferCount);
        b.push_back(slot->end);
        infos[last].commandBufferCount = static_cast<uint32_t>(b.size());
        infos[last].pCommandBuffers = b.data();
    }
    infos[first].commandBufferCount = static_cast<uint32_t>(a.size());
    infos[first].pCommandBuffers = a.data();
    const VkResult r = real(queue, count, infos.data(), fence);
    if (r == VK_SUCCESS) {
        Taken(slot);
    }
    return r;
}

VkResult TimedSubmit2(PFN_vkQueueSubmit2 real, VkQueue queue, uint32_t count, const VkSubmitInfo2* submits,
                      VkFence fence) {
    std::scoped_lock lock{g.mutex};
    int first = -1, last = -1;
    for (uint32_t i = 0; i < count; i++) {
        if (submits[i].commandBufferInfoCount > 0) {
            if (first < 0) {
                first = static_cast<int>(i);
            }
            last = static_cast<int>(i);
        }
    }
    Slot* slot = first >= 0 ? Take() : nullptr;
    if (!slot) {
        return real(queue, count, submits, fence);
    }
    auto info = [](VkCommandBuffer cb, uint32_t mask) {
        VkCommandBufferSubmitInfo c{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        c.commandBuffer = cb;
        c.deviceMask = mask;
        return c;
    };
    std::vector<VkSubmitInfo2> infos(submits, submits + count);
    std::vector<VkCommandBufferSubmitInfo> a, b;
    const VkSubmitInfo2& f = submits[first];
    a.push_back(info(slot->begin, f.pCommandBufferInfos[0].deviceMask));
    a.insert(a.end(), f.pCommandBufferInfos, f.pCommandBufferInfos + f.commandBufferInfoCount);
    const VkSubmitInfo2& l = submits[last];
    if (first == last) {
        a.push_back(info(slot->end, l.pCommandBufferInfos[0].deviceMask));
    } else {
        b.assign(l.pCommandBufferInfos, l.pCommandBufferInfos + l.commandBufferInfoCount);
        b.push_back(info(slot->end, l.pCommandBufferInfos[0].deviceMask));
        infos[last].commandBufferInfoCount = static_cast<uint32_t>(b.size());
        infos[last].pCommandBufferInfos = b.data();
    }
    infos[first].commandBufferInfoCount = static_cast<uint32_t>(a.size());
    infos[first].pCommandBufferInfos = a.data();
    const VkResult r = real(queue, count, infos.data(), fence);
    if (r == VK_SUCCESS) {
        Taken(slot);
    }
    return r;
}

} // namespace PSXR::VR::DynamicRes
