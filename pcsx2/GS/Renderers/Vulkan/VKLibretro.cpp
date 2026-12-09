// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "VKLibretro.h"

#include "common/Console.h"

#include <condition_variable>
#include <cstring>
#include <mutex>
#include <vector>

// Only the retro_hw_render_interface_vulkan layout is needed here; pull it
// from the core frontend's bundled header.
#define VK_NO_PROTOTYPES
#include "libretro_vulkan.h"

namespace VKLibretro
{
	bool Active = false;
	InitInfo Init;

	static retro_hw_render_interface_vulkan* s_hw_render = nullptr;

	static PFN_vkGetInstanceProcAddr s_vkGetInstanceProcAddr_org;
	static PFN_vkGetDeviceProcAddr s_vkGetDeviceProcAddr_org;
	static PFN_vkCreateDevice s_vkCreateDevice_org;
	static PFN_vkQueueSubmit s_vkQueueSubmit_org;
	static PFN_vkQueueWaitIdle s_vkQueueWaitIdle_org;
	static PFN_vkDeviceWaitIdle s_vkDeviceWaitIdle_org;

	static void AddNameUnique(std::vector<const char*>& list, const char* value)
	{
		for (const char* name : list)
		{
			if (!std::strcmp(value, name))
				return;
		}
		list.push_back(value);
	}

	// Merge the frontend's required device layers/extensions/features into
	// whatever GSDeviceVK asked for, and remember the created device so the
	// negotiation callback can return it to the frontend.
	static VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice_libretro(VkPhysicalDevice physicalDevice,
		const VkDeviceCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkDevice* pDevice)
	{
		VkDeviceCreateInfo info = *pCreateInfo;
		std::vector<const char*> layers(info.ppEnabledLayerNames, info.ppEnabledLayerNames + info.enabledLayerCount);
		std::vector<const char*> exts(
			info.ppEnabledExtensionNames, info.ppEnabledExtensionNames + info.enabledExtensionCount);

		for (unsigned i = 0; i < Init.num_required_device_layers; i++)
			AddNameUnique(layers, Init.required_device_layers[i]);
		for (unsigned i = 0; i < Init.num_required_device_extensions; i++)
			AddNameUnique(exts, Init.required_device_extensions[i]);

		// pEnabledFeatures may be null when features come in through pNext
		// (VkPhysicalDeviceFeatures2); only merge the plain struct case.
		VkPhysicalDeviceFeatures features{};
		if (info.pEnabledFeatures)
			features = *info.pEnabledFeatures;
		if (Init.required_features)
		{
			for (unsigned i = 0; i < sizeof(VkPhysicalDeviceFeatures) / sizeof(VkBool32); i++)
			{
				if (reinterpret_cast<const VkBool32*>(Init.required_features)[i])
					reinterpret_cast<VkBool32*>(&features)[i] = VK_TRUE;
			}
		}

		info.enabledLayerCount = static_cast<uint32_t>(layers.size());
		info.ppEnabledLayerNames = info.enabledLayerCount ? layers.data() : nullptr;
		info.enabledExtensionCount = static_cast<uint32_t>(exts.size());
		info.ppEnabledExtensionNames = info.enabledExtensionCount ? exts.data() : nullptr;
		if (info.pEnabledFeatures || Init.required_features)
			info.pEnabledFeatures = &features;

		if (Init.create_device_wrapper)
		{
			// v2: the frontend creates the device (or returns its own shared one) and keeps
			// ownership; GSDeviceVK already skips destroying Init.device.
			const VkDevice device = Init.create_device_wrapper(physicalDevice, Init.create_device_wrapper_opaque, &info);
			if (device == VK_NULL_HANDLE)
				return VK_ERROR_INITIALIZATION_FAILED;
			*pDevice = device;
			Init.device = device;
			return VK_SUCCESS;
		}

		const VkResult res = s_vkCreateDevice_org(physicalDevice, &info, pAllocator, pDevice);
		if (res == VK_SUCCESS)
			Init.device = *pDevice;
		return res;
	}

	// The graphics queue is shared with the frontend; every submit must hold
	// its queue lock.
	static VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit_libretro(
		VkQueue queue, uint32_t submitCount, const VkSubmitInfo* pSubmits, VkFence fence)
	{
		if (s_hw_render)
			s_hw_render->lock_queue(s_hw_render->handle);
		const VkResult res = s_vkQueueSubmit_org(queue, submitCount, pSubmits, fence);
		if (s_hw_render)
			s_hw_render->unlock_queue(s_hw_render->handle);
		return res;
	}

	// The waits use the queue too (vkDeviceWaitIdle every queue of the device): under the same lock,
	// so a present on the frontend's thread (pcsx2-qt's Flat presenter) never overlaps them.
	static VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle_libretro(VkQueue queue)
	{
		if (s_hw_render)
			s_hw_render->lock_queue(s_hw_render->handle);
		const VkResult res = s_vkQueueWaitIdle_org(queue);
		if (s_hw_render)
			s_hw_render->unlock_queue(s_hw_render->handle);
		return res;
	}

	static VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle_libretro(VkDevice device)
	{
		if (s_hw_render)
			s_hw_render->lock_queue(s_hw_render->handle);
		const VkResult res = s_vkDeviceWaitIdle_org(device);
		if (s_hw_render)
			s_hw_render->unlock_queue(s_hw_render->handle);
		return res;
	}

	static VKAPI_ATTR PFN_vkVoidFunction Intercept(PFN_vkVoidFunction fptr, const char* pName);

	static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr_libretro(VkDevice device, const char* pName)
	{
		PFN_vkVoidFunction fptr = s_vkGetDeviceProcAddr_org(device, pName);
		if (!fptr)
			return fptr;
		return Intercept(fptr, pName);
	}

	static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr_libretro(
		VkInstance instance, const char* pName)
	{
		PFN_vkVoidFunction fptr = s_vkGetInstanceProcAddr_org(instance, pName);
		if (!fptr)
			return fptr;
		return Intercept(fptr, pName);
	}

	static VKAPI_ATTR PFN_vkVoidFunction Intercept(PFN_vkVoidFunction fptr, const char* pName)
	{
		if (!std::strcmp(pName, "vkGetDeviceProcAddr"))
		{
			s_vkGetDeviceProcAddr_org = reinterpret_cast<PFN_vkGetDeviceProcAddr>(fptr);
			return reinterpret_cast<PFN_vkVoidFunction>(vkGetDeviceProcAddr_libretro);
		}
		if (!std::strcmp(pName, "vkCreateDevice"))
		{
			s_vkCreateDevice_org = reinterpret_cast<PFN_vkCreateDevice>(fptr);
			return reinterpret_cast<PFN_vkVoidFunction>(vkCreateDevice_libretro);
		}
		if (!std::strcmp(pName, "vkQueueSubmit"))
		{
			s_vkQueueSubmit_org = reinterpret_cast<PFN_vkQueueSubmit>(fptr);
			return reinterpret_cast<PFN_vkVoidFunction>(vkQueueSubmit_libretro);
		}
		if (!std::strcmp(pName, "vkQueueWaitIdle"))
		{
			s_vkQueueWaitIdle_org = reinterpret_cast<PFN_vkQueueWaitIdle>(fptr);
			return reinterpret_cast<PFN_vkVoidFunction>(vkQueueWaitIdle_libretro);
		}
		if (!std::strcmp(pName, "vkDeviceWaitIdle"))
		{
			s_vkDeviceWaitIdle_org = reinterpret_cast<PFN_vkDeviceWaitIdle>(fptr);
			return reinterpret_cast<PFN_vkVoidFunction>(vkDeviceWaitIdle_libretro);
		}
		return fptr;
	}

	void InstallWraps()
	{
		// PSXR desktop: pcsx2-qt may switch to VR more than once; wrapping the wrapper would recurse.
		if (vkGetInstanceProcAddr == vkGetInstanceProcAddr_libretro)
			return;
		s_vkGetInstanceProcAddr_org = vkGetInstanceProcAddr;
		vkGetInstanceProcAddr = vkGetInstanceProcAddr_libretro;
	}

	void SetHWRenderInterface(void* iface)
	{
		s_hw_render = static_cast<retro_hw_render_interface_vulkan*>(iface);
	}

	void* GetHWRenderInterface()
	{
		return s_hw_render;
	}

	static std::mutex s_frame_mutex;
	static std::condition_variable s_frame_consumed_cv;
	static Frame s_frame;
	static u64 s_frame_serial = 0;
	static u64 s_frame_consumed = 0;
	static bool s_pacing = false;

	static FrameSink s_sink = nullptr;
	static void* s_sink_opaque = nullptr;

	void SetFrameSink(FrameSink sink, void* opaque)
	{
		std::lock_guard<std::mutex> lock(s_frame_mutex);
		s_sink = sink;
		s_sink_opaque = opaque;
	}

	static HostWindowSink s_window_sink = nullptr;
	static WindowInfo s_host_window; // s_frame_mutex

	void SetHostWindowSink(HostWindowSink sink)
	{
		std::lock_guard<std::mutex> lock(s_frame_mutex);
		s_window_sink = sink;
	}

	void NoteHostWindow(const WindowInfo& window)
	{
		HostWindowSink sink;
		{
			std::lock_guard<std::mutex> lock(s_frame_mutex);
			sink = s_window_sink;
			s_host_window = window;
		}
		if (sink)
			sink(window);
	}

	void NoteHostWindowSize(u32 width, u32 height, float scale)
	{
		WindowInfo window;
		{
			std::lock_guard<std::mutex> lock(s_frame_mutex);
			s_host_window.surface_width = width;
			s_host_window.surface_height = height;
			s_host_window.surface_scale = scale;
			window = s_host_window;
		}
		NoteHostWindow(window);
	}

	bool ForPsxrHost()
	{
		std::lock_guard<std::mutex> lock(s_frame_mutex);
		return Active && s_sink != nullptr;
	}

	void NotifyClosing()
	{
		FrameSink sink;
		void* opaque;
		{
			std::lock_guard<std::mutex> lock(s_frame_mutex);
			sink = s_sink;
			opaque = s_sink_opaque;
		}
		if (sink)
			sink(Frame{}, opaque);
	}

	void PublishFrame(const Frame& frame)
	{
		{
			// PSXR desktop: straight to pcsx2-qt's VR host, on this (the GS) thread.
			FrameSink sink;
			void* opaque;
			{
				std::lock_guard<std::mutex> lock(s_frame_mutex);
				sink = s_sink;
				opaque = s_sink_opaque;
			}
			if (sink)
				sink(frame, opaque);
		}
		std::unique_lock<std::mutex> lock(s_frame_mutex);
		s_frame = frame;
		s_frame_serial++;
		// Block the GS thread until retro_run picks the frame up (or pacing
		// gets aborted for shutdown): one presented frame per retro_run.
		s_frame_consumed_cv.wait(
			lock, []() { return !s_pacing || s_frame_consumed == s_frame_serial; });
	}

	bool ConsumeFrame(Frame* out_frame)
	{
		std::lock_guard<std::mutex> lock(s_frame_mutex);
		if (s_frame_serial == s_frame_consumed || s_frame.image == VK_NULL_HANDLE)
			return false;
		s_frame_consumed = s_frame_serial;
		*out_frame = s_frame;
		s_frame_consumed_cv.notify_all();
		return true;
	}

	void SetPacing(bool enabled)
	{
		std::lock_guard<std::mutex> lock(s_frame_mutex);
		s_pacing = enabled;
		if (!enabled)
			s_frame_consumed_cv.notify_all();
	}

	void AbortPacing()
	{
		SetPacing(false);
	}

	void Shutdown()
	{
		Init = InitInfo();
		s_hw_render = nullptr;
		std::lock_guard<std::mutex> lock(s_frame_mutex);
		s_frame = Frame();
		s_frame_serial = 0;
		s_frame_consumed = 0;
		s_pacing = false;
		s_frame_consumed_cv.notify_all();
	}
} // namespace VKLibretro
