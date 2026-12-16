// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0+

// PSXR foveation, the PS2 side (GSFoveationVK.h). The rings are Azahar VR's (vk_foveation.h
// RateForDistance, MakeRateImage: ellipses of the picture, radius 1 = half its size); the render
// pass with the attachment follows Azahar's vk_render_manager.cpp GetRenderpassFsr.

#include "GS/Renderers/Vulkan/GSFoveationVK.h"

#include "common/Console.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <mutex>
#include <vector>

namespace GSFoveation
{
	namespace
	{
		std::atomic<bool> s_frontend_can{false};
		std::mutex s_mutex;
		Frame s_frame;

		struct Display
		{
			int width = 0, height = 0;
			GSVector4i rect = GSVector4i::zero();
			bool packed = false;
		};
		Display s_display; // the GS thread
	} // namespace

	u64 InputsKey(const Frame& f, u32 width, u32 height)
	{
		// FNV-1a over everything MakeRateImage reads: the frame's answer, the display and the target's size.
		u64 h = 1469598103934665603ull;
		const auto mix = [&h](const void* p, size_t n) {
			const u8* b = static_cast<const u8*>(p);
			for (size_t i = 0; i < n; i++)
				h = (h ^ b[i]) * 1099511628211ull;
		};
		mix(&f.level, sizeof(f.level));
		mix(&f.inner, sizeof(f.inner));
		mix(&f.middle, sizeof(f.middle));
		mix(&f.middle_rate, 1);
		mix(&f.outer_rate, 1);
		mix(f.u, sizeof(f.u));
		mix(f.v, sizeof(f.v));
		mix(&s_display.width, sizeof(int));
		mix(&s_display.height, sizeof(int));
		mix(&s_display.rect, sizeof(s_display.rect));
		mix(&s_display.packed, sizeof(bool));
		mix(&width, sizeof(width));
		mix(&height, sizeof(height));
		return h | 1;
	}

	void SetFrontendCan(bool can)
	{
		s_frontend_can.store(can, std::memory_order_relaxed);
	}

	bool FrontendCan()
	{
		return s_frontend_can.load(std::memory_order_relaxed);
	}

	void SetFrame(const Frame& frame)
	{
		std::lock_guard lock(s_mutex);
		s_frame = frame;
	}

	Frame GetFrame()
	{
		std::lock_guard lock(s_mutex);
		return s_frame;
	}

	void NoteDisplayTarget(int width, int height, const GSVector4i& rect, bool packed)
	{
		s_display.width = width;
		s_display.height = height;
		s_display.rect = rect.rintersect(GSVector4i(0, 0, width, height));
		s_display.packed = packed;
	}

	bool IsDisplaySize(int width, int height)
	{
		return s_display.width == width && s_display.height == height && !s_display.rect.rempty();
	}

	u8 RateForDistance(const Frame& f, float d)
	{
		if (f.level == 0)
			return 0;
		const float middle = std::max(f.inner, f.middle);
		if (d <= f.inner)
			return 0;
		if (d <= middle)
			return f.middle_rate;
		return f.outer_rate;
	}

	void MakeRateImage(const Frame& f, u32 width, u32 height, u32 texel, std::vector<u8>* out, u64* key)
	{
		const u32 w = (width + texel - 1) / texel;
		const u32 h = (height + texel - 1) / texel;
		out->assign(static_cast<size_t>(w) * h, 0);
		const Display& d = s_display;
		const bool display = f.level > 0 && d.width == static_cast<int>(width) &&
		                     d.height == static_cast<int>(height) && !d.rect.rempty();
		if (!display)
		{
			*key = 0; // all full rate
			return;
		}
		// Each eye's picture in the target: the displayed rectangle, or its half of a packed target.
		struct Eye
		{
			float x, y, w, h, u, v;
		};
		std::array<Eye, 2> eyes;
		int count = 1;
		const float rx = static_cast<float>(d.rect.x), ry = static_cast<float>(d.rect.y);
		const float rw = static_cast<float>(d.rect.width()), rh = static_cast<float>(d.rect.height());
		if (d.packed)
		{
			// A packed target is two eyes wide: the picture's rectangle (one eye's pixels) in the left half, and again
			// from the middle for eye 1 (GSPackedStereo::NativeReadPixels).
			count = 2;
			for (int e = 0; e < 2; e++)
				eyes[e] = {rx + e * (width / 2), ry, rw, rh, f.u[e], f.v[e]};
		}
		else
		{
			// One picture both eyes see (the host gives the same centre twice).
			eyes[0] = {rx, ry, rw, rh, 0.5f * (f.u[0] + f.u[1]), 0.5f * (f.v[0] + f.v[1])};
		}
		const float t = static_cast<float>(texel);
		for (u32 y = 0; y < h; y++)
		{
			const float py = (static_cast<float>(y) + 0.5f) * t;
			for (u32 x = 0; x < w; x++)
			{
				const float px = (static_cast<float>(x) + 0.5f) * t;
				float dist = 1e9f;
				for (int e = 0; e < count; e++)
				{
					const Eye& a = eyes[e];
					const float dx = ((px - a.x) / a.w - a.u) * 2.0f;
					const float dy = ((py - a.y) / a.h - a.v) * 2.0f;
					dist = std::min(dist, std::sqrt(dx * dx + dy * dy));
				}
				(*out)[static_cast<size_t>(y) * w + x] = RateForDistance(f, dist);
			}
		}
		// The content: FNV-1a over the bytes (one image a frame at most, a few ten thousand bytes).
		u64 hsh = 1469598103934665603ull;
		for (const u8 b : *out)
			hsh = (hsh ^ b) * 1099511628211ull;
		*key = hsh | 1;
	}
} // namespace GSFoveation

namespace GSFoveationVK
{
	namespace
	{
		struct RateImage
		{
			u32 width = 0, height = 0; // the framebuffer's size in pixels
			VkImage image = VK_NULL_HANDLE;
			VmaAllocation image_alloc = nullptr;
			VkImageView view = VK_NULL_HANDLE;
			VkBuffer buffer = VK_NULL_HANDLE; // the upload's source (written with vkCmdUpdateBuffer)
			VmaAllocation buffer_alloc = nullptr;
			u64 key = ~0ull; // the content uploaded (~0: none yet, its layout undefined)
			u64 inputs = 0; // what that content was made from (InputsKey): a pass on the same frame makes nothing
		};

		VkPhysicalDeviceFragmentShadingRateFeaturesKHR s_features = {
			VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR};
		VkPhysicalDeviceFragmentShadingRatePropertiesKHR s_props = {
			VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_PROPERTIES_KHR};
		VkPipelineFragmentShadingRateStateCreateInfoKHR s_pipeline_state = {
			VK_STRUCTURE_TYPE_PIPELINE_FRAGMENT_SHADING_RATE_STATE_CREATE_INFO_KHR};
		PFN_vkCreateRenderPass2KHR s_create_render_pass2 = nullptr;
		bool s_enabled = false;
		u32 s_texel = 8;
		VkDevice s_device = VK_NULL_HANDLE;
		VmaAllocator s_allocator = nullptr;
		std::vector<RateImage> s_images;
		std::vector<u8> s_scratch;
		u32 s_passes = 0, s_uploads = 0;

		RateImage* Find(u32 width, u32 height)
		{
			for (RateImage& r : s_images)
			{
				if (r.width == width && r.height == height)
					return &r;
			}
			return nullptr;
		}

		RateImage* Make(u32 width, u32 height)
		{
			const u32 w = (width + s_texel - 1) / s_texel;
			const u32 h = (height + s_texel - 1) / s_texel;
			RateImage r;
			r.width = width;
			r.height = height;
			const VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, nullptr, 0, VK_IMAGE_TYPE_2D,
				VK_FORMAT_R8_UINT, {w, h, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
				VK_IMAGE_USAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
				VK_SHARING_MODE_EXCLUSIVE, 0, nullptr, VK_IMAGE_LAYOUT_UNDEFINED};
			VmaAllocationCreateInfo aci = {};
			aci.usage = VMA_MEMORY_USAGE_GPU_ONLY;
			if (vmaCreateImage(s_allocator, &ici, &aci, &r.image, &r.image_alloc, nullptr) != VK_SUCCESS)
			{
				Console.Error("VK: foveation: the rate image (%ux%u) could not be made", w, h);
				return nullptr;
			}
			const VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, r.image,
				VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8_UINT, {},
				{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
			const VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0,
				(static_cast<VkDeviceSize>(w) * h + 3) & ~3ull,
				VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, 0,
				nullptr};
			if (vkCreateImageView(s_device, &vci, nullptr, &r.view) != VK_SUCCESS ||
				vmaCreateBuffer(s_allocator, &bci, &aci, &r.buffer, &r.buffer_alloc, nullptr) != VK_SUCCESS)
			{
				Console.Error("VK: foveation: the rate image's view or buffer could not be made");
				if (r.view)
					vkDestroyImageView(s_device, r.view, nullptr);
				vmaDestroyImage(s_allocator, r.image, r.image_alloc);
				return nullptr;
			}
			s_images.push_back(r);
			DevCon.WriteLn("VK: foveation: a rate image for %ux%u targets (%ux%u texels of %u px)", width, height, w,
				h, s_texel);
			return &s_images.back();
		}

		const char* RateName(u8 r)
		{
			static constexpr const char* names[] = {"1x1", "1x2", "1x4", "?", "2x1", "2x2", "2x4", "?", "4x1",
				"4x2", "4x4"};
			return r < std::size(names) ? names[r] : "?";
		}
	} // namespace

	bool WantExtension()
	{
		return GSFoveation::FrontendCan();
	}

	void* DeviceFeatures()
	{
		s_features.pNext = nullptr;
		s_features.pipelineFragmentShadingRate = VK_TRUE;
		s_features.primitiveFragmentShadingRate = VK_FALSE;
		s_features.attachmentFragmentShadingRate = VK_TRUE;
		return &s_features;
	}

	bool Init(VkInstance instance, VkPhysicalDevice gpu, VkDevice device, VmaAllocator allocator)
	{
		s_enabled = false;
		s_device = device;
		s_allocator = allocator;
		s_images.clear();
		VkPhysicalDeviceFragmentShadingRateFeaturesKHR f = {
			VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR};
		VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f};
		vkGetPhysicalDeviceFeatures2(gpu, &f2);
		s_props.pNext = nullptr;
		VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &s_props};
		vkGetPhysicalDeviceProperties2(gpu, &p2);
		s_create_render_pass2 =
			reinterpret_cast<PFN_vkCreateRenderPass2KHR>(vkGetDeviceProcAddr(device, "vkCreateRenderPass2KHR"));
		if (!s_create_render_pass2)
			s_create_render_pass2 =
				reinterpret_cast<PFN_vkCreateRenderPass2KHR>(vkGetDeviceProcAddr(device, "vkCreateRenderPass2"));
		if (!f.attachmentFragmentShadingRate || !s_create_render_pass2)
		{
			Console.WriteLn("VK: foveation: off (attachment rate %u, render pass 2 %s)", f.attachmentFragmentShadingRate,
				s_create_render_pass2 ? "yes" : "no");
			return false;
		}
		// Square texels of 8 px where the device allows (KartFrame's on Turnip), else the nearest it has.
		const VkExtent2D lo = s_props.minFragmentShadingRateAttachmentTexelSize;
		const VkExtent2D hi = s_props.maxFragmentShadingRateAttachmentTexelSize;
		s_texel = std::clamp(8u, std::max(lo.width, lo.height), std::min(hi.width, hi.height));
		s_pipeline_state.pNext = nullptr;
		s_pipeline_state.fragmentSize = {1, 1};
		s_pipeline_state.combinerOps[0] = VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR;
		s_pipeline_state.combinerOps[1] = VK_FRAGMENT_SHADING_RATE_COMBINER_OP_REPLACE_KHR;

		// What the device shades at each rate (an unlisted size is clamped to a smaller listed one).
		std::string rates;
		if (const auto get_rates = reinterpret_cast<PFN_vkGetPhysicalDeviceFragmentShadingRatesKHR>(
				vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFragmentShadingRatesKHR")))
		{
			u32 n = 0;
			get_rates(gpu, &n, nullptr);
			std::vector<VkPhysicalDeviceFragmentShadingRateKHR> list(
				n, {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_KHR});
			get_rates(gpu, &n, list.data());
			for (const auto& r : list)
				rates += " " + std::to_string(r.fragmentSize.width) + "x" + std::to_string(r.fragmentSize.height);
		}
		Console.WriteLn("VK: foveation: shading rate attachment on, texel %ux%u (device %ux%u..%ux%u), largest "
						"fragment %ux%u, rates:%s; coarse with shader depth %u, with interlock %u",
			s_texel, s_texel, lo.width, lo.height, hi.width, hi.height, s_props.maxFragmentSize.width,
			s_props.maxFragmentSize.height, rates.c_str(), s_props.fragmentShadingRateWithShaderDepthStencilWrites,
			s_props.fragmentShadingRateWithFragmentShaderInterlock);
		s_enabled = true;
		return true;
	}

	void Shutdown()
	{
		for (RateImage& r : s_images)
		{
			vkDestroyImageView(s_device, r.view, nullptr);
			vmaDestroyImage(s_allocator, r.image, r.image_alloc);
			vmaDestroyBuffer(s_allocator, r.buffer, r.buffer_alloc);
		}
		s_images.clear();
		s_enabled = false;
		s_device = VK_NULL_HANDLE;
		s_allocator = nullptr;
	}

	bool Enabled()
	{
		return s_enabled;
	}

	bool WantTarget(int width, int height, float upscale)
	{
		if (!s_enabled || upscale < 2.0f)
			return false;
		const GSFoveation::Frame f = GSFoveation::GetFrame();
		if (f.level == 0)
			return false;
		return GSFoveation::IsDisplaySize(width, height);
	}

	bool PipelineMayCoarsen(bool reads_target, bool writes_depth, bool interlock)
	{
		if (!s_enabled || reads_target)
			return false;
		if (writes_depth && !s_props.fragmentShadingRateWithShaderDepthStencilWrites)
			return false;
		if (interlock && !s_props.fragmentShadingRateWithFragmentShaderInterlock)
			return false;
		return true;
	}

	const void* PipelineState()
	{
		return &s_pipeline_state;
	}

	VkResult CreateRenderPass(VkDevice device, const VkRenderPassCreateInfo& info, VkRenderPass* pass)
	{
		// The v1 description as v2, the same in every field, and the rate attachment after the others.
		std::vector<VkAttachmentDescription2> attachments(info.attachmentCount + 1,
			VkAttachmentDescription2{VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2});
		for (u32 i = 0; i < info.attachmentCount; i++)
		{
			const VkAttachmentDescription& a = info.pAttachments[i];
			VkAttachmentDescription2& b = attachments[i];
			b.flags = a.flags;
			b.format = a.format;
			b.samples = a.samples;
			b.loadOp = a.loadOp;
			b.storeOp = a.storeOp;
			b.stencilLoadOp = a.stencilLoadOp;
			b.stencilStoreOp = a.stencilStoreOp;
			b.initialLayout = a.initialLayout;
			b.finalLayout = a.finalLayout;
		}
		const u32 rate_index = info.attachmentCount;
		VkAttachmentDescription2& rate = attachments[rate_index];
		rate.format = VK_FORMAT_R8_UINT;
		rate.samples = VK_SAMPLE_COUNT_1_BIT;
		rate.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		rate.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		rate.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		rate.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		rate.initialLayout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
		rate.finalLayout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;

		const auto aspect_of = [&](u32 attachment) -> VkImageAspectFlags {
			if (attachment == VK_ATTACHMENT_UNUSED)
				return 0;
			switch (info.pAttachments[attachment].format)
			{
				case VK_FORMAT_D16_UNORM:
				case VK_FORMAT_D32_SFLOAT:
				case VK_FORMAT_X8_D24_UNORM_PACK32:
					return VK_IMAGE_ASPECT_DEPTH_BIT;
				case VK_FORMAT_D16_UNORM_S8_UINT:
				case VK_FORMAT_D24_UNORM_S8_UINT:
				case VK_FORMAT_D32_SFLOAT_S8_UINT:
					return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
				default:
					return VK_IMAGE_ASPECT_COLOR_BIT;
			}
		};
		const auto ref2 = [&](const VkAttachmentReference& r, bool input) {
			VkAttachmentReference2 o = {VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2};
			o.attachment = r.attachment;
			o.layout = r.layout;
			o.aspectMask = input ? aspect_of(r.attachment) : 0; // only input attachments need one
			return o;
		};

		// One subpass in every GS pass; a list for each kind of reference, kept alive to the create.
		std::vector<std::vector<VkAttachmentReference2>> keep;
		std::vector<VkSubpassDescription2> subpasses(info.subpassCount, {VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2});
		std::vector<VkFragmentShadingRateAttachmentInfoKHR> rate_infos(info.subpassCount,
			{VK_STRUCTURE_TYPE_FRAGMENT_SHADING_RATE_ATTACHMENT_INFO_KHR});
		const VkAttachmentReference2 rate_ref = {VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, rate_index,
			VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR, 0};
		keep.reserve(info.subpassCount * 4);
		for (u32 s = 0; s < info.subpassCount; s++)
		{
			const VkSubpassDescription& a = info.pSubpasses[s];
			VkSubpassDescription2& b = subpasses[s];
			b.flags = a.flags;
			b.pipelineBindPoint = a.pipelineBindPoint;
			const auto list = [&](const VkAttachmentReference* refs, u32 count, bool input) -> const VkAttachmentReference2* {
				if (!refs || count == 0)
					return nullptr;
				keep.emplace_back();
				for (u32 i = 0; i < count; i++)
					keep.back().push_back(ref2(refs[i], input));
				return keep.back().data();
			};
			b.inputAttachmentCount = a.inputAttachmentCount;
			b.pInputAttachments = list(a.pInputAttachments, a.inputAttachmentCount, true);
			b.colorAttachmentCount = a.colorAttachmentCount;
			b.pColorAttachments = list(a.pColorAttachments, a.colorAttachmentCount, false);
			b.pResolveAttachments = list(a.pResolveAttachments, a.colorAttachmentCount, false);
			b.pDepthStencilAttachment = list(a.pDepthStencilAttachment, a.pDepthStencilAttachment ? 1 : 0, false);
			b.preserveAttachmentCount = a.preserveAttachmentCount;
			b.pPreserveAttachments = a.pPreserveAttachments;
			rate_infos[s].pFragmentShadingRateAttachment = &rate_ref;
			rate_infos[s].shadingRateAttachmentTexelSize = {s_texel, s_texel};
			b.pNext = &rate_infos[s];
		}
		std::vector<VkSubpassDependency2> deps(info.dependencyCount, {VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2});
		for (u32 i = 0; i < info.dependencyCount; i++)
		{
			const VkSubpassDependency& a = info.pDependencies[i];
			VkSubpassDependency2& b = deps[i];
			b.srcSubpass = a.srcSubpass;
			b.dstSubpass = a.dstSubpass;
			b.srcStageMask = a.srcStageMask;
			b.dstStageMask = a.dstStageMask;
			b.srcAccessMask = a.srcAccessMask;
			b.dstAccessMask = a.dstAccessMask;
			b.dependencyFlags = a.dependencyFlags;
		}
		VkRenderPassCreateInfo2 ci = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2};
		ci.flags = info.flags;
		ci.attachmentCount = static_cast<u32>(attachments.size());
		ci.pAttachments = attachments.data();
		ci.subpassCount = static_cast<u32>(subpasses.size());
		ci.pSubpasses = subpasses.data();
		ci.dependencyCount = static_cast<u32>(deps.size());
		ci.pDependencies = deps.empty() ? nullptr : deps.data();
		return s_create_render_pass2(device, &ci, nullptr, pass);
	}

	VkImageView RateView(u32 width, u32 height)
	{
		RateImage* r = Find(width, height);
		if (!r)
			r = Make(width, height);
		return r ? r->view : VK_NULL_HANDLE;
	}

	void Refresh(VkCommandBuffer cmd, u32 width, u32 height)
	{
		RateImage* r = Find(width, height);
		if (!r)
			return;
		const GSFoveation::Frame f = GSFoveation::GetFrame();
		u64 key = 0;
		// Only when what it is made from changed: a frame switches targets hundreds of times.
		const u64 inputs = GSFoveation::InputsKey(f, width, height);
		if (inputs == r->inputs)
			return;
		r->inputs = inputs;
		GSFoveation::MakeRateImage(f, width, height, s_texel, &s_scratch, &key);
		if (key == r->key)
			return;
		const bool first = r->key == ~0ull;
		r->key = key;
		s_uploads++;
		{
			// PSXR next-rows: each change of level, ring or rate as the rate images take it (the
			// menu's Foveated Rendering and its four rows mid-game; the line below is only for the
			// first uploads and every 600th).
			static u32 s_said_level = ~0u, s_said_rates = ~0u;
			static float s_said_inner = -1.0f, s_said_middle = -1.0f;
			const u32 rates = (static_cast<u32>(f.middle_rate) << 8) | f.outer_rate;
			if (f.level != s_said_level || f.inner != s_said_inner || f.middle != s_said_middle || rates != s_said_rates)
			{
				s_said_level = f.level;
				s_said_inner = f.inner;
				s_said_middle = f.middle;
				s_said_rates = rates;
				Console.WriteLn("VK: foveation: now level %u, rings %.2f/%.2f, rates %s/%s (upload %u, %ux%u)", f.level,
					f.inner, f.middle, RateName(f.middle_rate), RateName(f.outer_rate), s_uploads, width, height);
			}
		}

		// The bytes go in with the command buffer (vkCmdUpdateBuffer: at most 64 KiB each), so a rate
		// image still read by an earlier pass is never written from the CPU.
		const VkDeviceSize size = s_scratch.size();
		s_scratch.resize((size + 3) & ~static_cast<size_t>(3), 0);
		const VkBufferMemoryBarrier before_write = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr,
			VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED,
			r->buffer, 0, VK_WHOLE_SIZE};
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1,
			&before_write, 0, nullptr);
		for (size_t off = 0; off < s_scratch.size(); off += 65536)
		{
			const size_t n = std::min<size_t>(65536, s_scratch.size() - off);
			vkCmdUpdateBuffer(cmd, r->buffer, off, n, s_scratch.data() + off);
		}
		const VkBufferMemoryBarrier written = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr,
			VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED,
			r->buffer, 0, VK_WHOLE_SIZE};
		const VkImageMemoryBarrier to_dst = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr,
			first ? 0u : VK_ACCESS_FRAGMENT_SHADING_RATE_ATTACHMENT_READ_BIT_KHR, VK_ACCESS_TRANSFER_WRITE_BIT,
			first ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR,
			VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, r->image,
			{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
		vkCmdPipelineBarrier(cmd,
			VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR,
			VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, &written, 1, &to_dst);
		const u32 w = (width + s_texel - 1) / s_texel;
		const u32 h = (height + s_texel - 1) / s_texel;
		const VkBufferImageCopy copy = {0, w, h, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {w, h, 1}};
		vkCmdCopyBufferToImage(cmd, r->buffer, r->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
		const VkImageMemoryBarrier to_rate = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr,
			VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_FRAGMENT_SHADING_RATE_ATTACHMENT_READ_BIT_KHR,
			VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR,
			VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, r->image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR, 0, 0, nullptr, 0, nullptr, 1, &to_rate);
		// A test: PSXR_FOVEATION_DUMP=PREFIX writes the first uploads' rate images as PREFIX-WxH-N.pgm (one byte a
		// texel: 0 full rate, up to 255 for 4x4).
		if (const char* dump = std::getenv("PSXR_FOVEATION_DUMP"); dump && *dump && s_uploads <= 8)
		{
			const std::string path = std::string(dump) + "-" + std::to_string(width) + "x" + std::to_string(height) + "-" +
			                         std::to_string(s_uploads) + ".pgm";
			if (std::FILE* fp = std::fopen(path.c_str(), "wb"))
			{
				std::fprintf(fp, "P5\n%u %u\n255\n", w, h);
				for (size_t i = 0; i < static_cast<size_t>(w) * h; i++)
				{
					const u8 r = s_scratch[i];
					std::fputc(static_cast<int>(((r >> 2) + (r & 3)) * 63), fp); // log2 w + log2 h: 0..4
				}
				std::fclose(fp);
			}
		}
		if (s_uploads <= 3 || (s_uploads % 600) == 0)
		{
			Console.WriteLn("VK: foveation: rate image %ux%u: level %u, rings %.2f/%.2f, rates %s/%s, centre %.2f,%.2f "
							"(%s); %u uploads, %u passes",
				width, height, f.level, f.inner, f.middle, RateName(f.middle_rate), RateName(f.outer_rate),
				0.5f * (f.u[0] + f.u[1]), 0.5f * (f.v[0] + f.v[1]), key ? (f.gaze ? "gaze" : "fixed") : "full rate",
				s_uploads, s_passes);
		}
	}

	void NotePass()
	{
		// A line every 20000 passes with the rate attachment (a few seconds of a 3D game).
		if ((++s_passes % 20000) == 0)
			Console.WriteLn("VK: foveation: %u passes with the rate attachment, %u rate uploads", s_passes, s_uploads);
	}
} // namespace GSFoveationVK
