// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

#include "vulkan_psxr_foveation.h"
#include "psxr_foveation.h"

#include "common/log.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

Log_SetChannel(PSXRFoveation);

namespace PSXRFoveationVK {
namespace {
struct RateImage
{
  u32 width = 0, height = 0; // the target's size in pixels
  int eye = 0;
  VkImage image = VK_NULL_HANDLE;
  VmaAllocation image_alloc = nullptr;
  VkImageView view = VK_NULL_HANDLE;
  VkBuffer buffer = VK_NULL_HANDLE; // the upload's source (written with vkCmdUpdateBuffer)
  VmaAllocation buffer_alloc = nullptr;
  bool written = false; // its layout is the attachment's (else undefined)
  u64 inputs = 0;       // what the content was made from (InputsKey)
  std::vector<u8> content;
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
u32 s_uploads = 0;

RateImage* Find(u32 width, u32 height, int eye)
{
  for (RateImage& r : s_images)
  {
    if (r.width == width && r.height == height && r.eye == eye)
      return &r;
  }
  return nullptr;
}

RateImage* Make(u32 width, u32 height, int eye)
{
  const u32 w = (width + s_texel - 1) / s_texel;
  const u32 h = (height + s_texel - 1) / s_texel;
  RateImage r;
  r.width = width;
  r.height = height;
  r.eye = eye;
  const VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                                 nullptr,
                                 0,
                                 VK_IMAGE_TYPE_2D,
                                 VK_FORMAT_R8_UINT,
                                 {w, h, 1},
                                 1,
                                 1,
                                 VK_SAMPLE_COUNT_1_BIT,
                                 VK_IMAGE_TILING_OPTIMAL,
                                 VK_IMAGE_USAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR |
                                   VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                 VK_SHARING_MODE_EXCLUSIVE,
                                 0,
                                 nullptr,
                                 VK_IMAGE_LAYOUT_UNDEFINED};
  VmaAllocationCreateInfo aci = {};
  aci.usage = VMA_MEMORY_USAGE_GPU_ONLY;
  if (vmaCreateImage(s_allocator, &ici, &aci, &r.image, &r.image_alloc, nullptr) != VK_SUCCESS)
  {
    ERROR_LOG("The rate image ({}x{}) could not be made", w, h);
    return nullptr;
  }
  const VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                     nullptr,
                                     0,
                                     r.image,
                                     VK_IMAGE_VIEW_TYPE_2D,
                                     VK_FORMAT_R8_UINT,
                                     {},
                                     {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
  const VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                  nullptr,
                                  0,
                                  (static_cast<VkDeviceSize>(w) * h + 3) & ~3ull,
                                  VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                  VK_SHARING_MODE_EXCLUSIVE,
                                  0,
                                  nullptr};
  if (vkCreateImageView(s_device, &vci, nullptr, &r.view) != VK_SUCCESS ||
      vmaCreateBuffer(s_allocator, &bci, &aci, &r.buffer, &r.buffer_alloc, nullptr) != VK_SUCCESS)
  {
    ERROR_LOG("The rate image's view or buffer could not be made");
    if (r.view)
      vkDestroyImageView(s_device, r.view, nullptr);
    vmaDestroyImage(s_allocator, r.image, r.image_alloc);
    return nullptr;
  }
  s_images.push_back(std::move(r));
  INFO_LOG("A rate image for {}x{} targets, eye {} ({}x{} texels of {} px)", width, height, eye, w, h, s_texel);
  return &s_images.back();
}

const char* RateName(u8 r)
{
  static constexpr const char* names[] = {"1x1", "1x2", "1x4", "?", "2x1", "2x2", "2x4", "?", "4x1", "4x2", "4x4"};
  return r < std::size(names) ? names[r] : "?";
}
} // namespace

bool WantExtensions()
{
  return PSXRFoveation::FrontendCan();
}

bool SupportsAttachmentRate(VkPhysicalDevice gpu)
{
  const auto get_features = vkGetPhysicalDeviceFeatures2 ? vkGetPhysicalDeviceFeatures2 : vkGetPhysicalDeviceFeatures2KHR;
  if (!get_features)
    return false;
  VkPhysicalDeviceFragmentShadingRateFeaturesKHR f = {
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR};
  VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f, {}};
  get_features(gpu, &f2);
  return f.pipelineFragmentShadingRate && f.attachmentFragmentShadingRate;
}

void* DeviceFeatures()
{
  s_features.pNext = nullptr;
  s_features.pipelineFragmentShadingRate = VK_TRUE;
  s_features.primitiveFragmentShadingRate = VK_FALSE;
  s_features.attachmentFragmentShadingRate = VK_TRUE;
  return &s_features;
}

bool Init(VkInstance instance, VkPhysicalDevice gpu, VkDevice device, VmaAllocator allocator, bool dynamic_rendering)
{
  s_enabled = false;
  s_device = device;
  s_allocator = allocator;
  s_images.clear();
  s_uploads = 0;
  PSXRFoveation::SetDeviceReady(false, false, false);

  s_props.pNext = nullptr;
  VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &s_props, {}};
  vkGetPhysicalDeviceProperties2(gpu, &p2);
  s_create_render_pass2 =
    reinterpret_cast<PFN_vkCreateRenderPass2KHR>(vkGetDeviceProcAddr(device, "vkCreateRenderPass2KHR"));
  if (!s_create_render_pass2)
    s_create_render_pass2 = reinterpret_cast<PFN_vkCreateRenderPass2KHR>(vkGetDeviceProcAddr(device, "vkCreateRenderPass2"));
  if (!dynamic_rendering && !s_create_render_pass2)
  {
    INFO_LOG("Off: no dynamic rendering and no vkCreateRenderPass2");
    return false;
  }

  // Square texels of 8 px where the device allows (the Frame's Turnip), else the nearest it has.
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
    std::vector<VkPhysicalDeviceFragmentShadingRateKHR> list(n,
                                                             {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_KHR});
    get_rates(gpu, &n, list.data());
    for (const auto& r : list)
      rates += " " + std::to_string(r.fragmentSize.width) + "x" + std::to_string(r.fragmentSize.height);
  }
  INFO_LOG("Shading rate attachment on ({}), texel {}x{} (device {}x{}..{}x{}), largest fragment {}x{}, rates:{}; "
           "coarse with shader depth {}, with interlock {}",
           dynamic_rendering ? "dynamic rendering" : "render pass 2", s_texel, s_texel, lo.width, lo.height, hi.width,
           hi.height, s_props.maxFragmentSize.width, s_props.maxFragmentSize.height, rates,
           s_props.fragmentShadingRateWithShaderDepthStencilWrites,
           s_props.fragmentShadingRateWithFragmentShaderInterlock);
  s_enabled = true;
  PSXRFoveation::SetDeviceReady(true, s_props.fragmentShadingRateWithShaderDepthStencilWrites != VK_FALSE,
                                s_props.fragmentShadingRateWithFragmentShaderInterlock != VK_FALSE);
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
  PSXRFoveation::SetDeviceReady(false, false, false);
}

bool Enabled()
{
  return s_enabled;
}

u32 Texel()
{
  return s_texel;
}

const VkPipelineFragmentShadingRateStateCreateInfoKHR& PipelineState()
{
  return s_pipeline_state;
}

VkResult CreateRenderPass(VkDevice device, const VkRenderPassCreateInfo& info, VkRenderPass* pass)
{
  if (!s_create_render_pass2)
    return VK_ERROR_FEATURE_NOT_PRESENT;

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

  // A list for each kind of reference, kept alive to the create.
  std::vector<std::vector<VkAttachmentReference2>> keep;
  keep.reserve(info.subpassCount * 4);
  std::vector<VkSubpassDescription2> subpasses(info.subpassCount, {VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2});
  std::vector<VkFragmentShadingRateAttachmentInfoKHR> rate_infos(
    info.subpassCount, {VK_STRUCTURE_TYPE_FRAGMENT_SHADING_RATE_ATTACHMENT_INFO_KHR});
  const VkAttachmentReference2 rate_ref = {VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, rate_index,
                                           VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR, 0};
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

VkImageView RateView(u32 width, u32 height, int eye)
{
  RateImage* r = Find(width, height, eye);
  if (!r)
    r = Make(width, height, eye);
  return r ? r->view : VK_NULL_HANDLE;
}

void Refresh(VkCommandBuffer cmd, u32 width, u32 height, int eye)
{
  RateImage* r = Find(width, height, eye);
  if (!r)
    r = Make(width, height, eye);
  if (!r)
    return;
  const PSXRFoveation::Frame& f = PSXRFoveation::GetFrame();
  // Only when what it is made from changed: a frame starts the VRAM pass many times.
  const u64 inputs = PSXRFoveation::InputsKey(f, eye, width, height);
  if (r->written && inputs == r->inputs)
    return;
  r->inputs = inputs;
  PSXRFoveation::MakeRateImage(f, eye, width, height, s_texel, &s_scratch);
  if (r->written && s_scratch == r->content)
    return;
  r->content = s_scratch;
  s_uploads++;

  // The bytes go in with the command buffer (vkCmdUpdateBuffer: at most 64 KiB each), so a rate image still read
  // by an earlier pass is never written from the CPU.
  const VkDeviceSize size = s_scratch.size();
  s_scratch.resize((size + 3) & ~static_cast<size_t>(3), 0);
  const VkBufferMemoryBarrier before_write = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                                              nullptr,
                                              VK_ACCESS_TRANSFER_READ_BIT,
                                              VK_ACCESS_TRANSFER_WRITE_BIT,
                                              VK_QUEUE_FAMILY_IGNORED,
                                              VK_QUEUE_FAMILY_IGNORED,
                                              r->buffer,
                                              0,
                                              VK_WHOLE_SIZE};
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1,
                       &before_write, 0, nullptr);
  for (size_t off = 0; off < s_scratch.size(); off += 65536)
  {
    const size_t n = std::min<size_t>(65536, s_scratch.size() - off);
    vkCmdUpdateBuffer(cmd, r->buffer, off, n, s_scratch.data() + off);
  }
  const bool first = !r->written;
  const VkBufferMemoryBarrier written = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                                         nullptr,
                                         VK_ACCESS_TRANSFER_WRITE_BIT,
                                         VK_ACCESS_TRANSFER_READ_BIT,
                                         VK_QUEUE_FAMILY_IGNORED,
                                         VK_QUEUE_FAMILY_IGNORED,
                                         r->buffer,
                                         0,
                                         VK_WHOLE_SIZE};
  const VkImageMemoryBarrier to_dst = {
    VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
    nullptr,
    first ? 0u : static_cast<VkAccessFlags>(VK_ACCESS_FRAGMENT_SHADING_RATE_ATTACHMENT_READ_BIT_KHR),
    VK_ACCESS_TRANSFER_WRITE_BIT,
    first ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR,
    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
    VK_QUEUE_FAMILY_IGNORED,
    VK_QUEUE_FAMILY_IGNORED,
    r->image,
    {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, &written, 1, &to_dst);
  const u32 w = (width + s_texel - 1) / s_texel;
  const u32 h = (height + s_texel - 1) / s_texel;
  const VkBufferImageCopy copy = {0, w, h, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {w, h, 1}};
  vkCmdCopyBufferToImage(cmd, r->buffer, r->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  const VkImageMemoryBarrier to_rate = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                        nullptr,
                                        VK_ACCESS_TRANSFER_WRITE_BIT,
                                        VK_ACCESS_FRAGMENT_SHADING_RATE_ATTACHMENT_READ_BIT_KHR,
                                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                        VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR,
                                        VK_QUEUE_FAMILY_IGNORED,
                                        VK_QUEUE_FAMILY_IGNORED,
                                        r->image,
                                        {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR,
                       0, 0, nullptr, 0, nullptr, 1, &to_rate);
  r->written = true;

  // A test: PSXR_FOVEATION_DUMP=PREFIX writes the first uploads' rate images as PREFIX-WxH-eE-N.pgm (one byte a
  // texel: 0 full rate, up to 252 for 4x4).
  if (const char* dump = std::getenv("PSXR_FOVEATION_DUMP"); dump && *dump && s_uploads <= 16)
  {
    const std::string path = std::string(dump) + "-" + std::to_string(width) + "x" + std::to_string(height) + "-e" +
                             std::to_string(eye) + "-" + std::to_string(s_uploads) + ".pgm";
    if (std::FILE* fp = std::fopen(path.c_str(), "wb"))
    {
      std::fprintf(fp, "P5\n%u %u\n255\n", w, h);
      for (size_t i = 0; i < static_cast<size_t>(w) * h; i++)
      {
        const u8 b = r->content[i];
        std::fputc(static_cast<int>(((b >> 2) + (b & 3)) * 63), fp); // log2 w + log2 h: 0..4
      }
      std::fclose(fp);
    }
  }
  if (s_uploads <= 4 || (s_uploads % 600) == 0)
  {
    INFO_LOG("Rate image {}x{} eye {}: level {}, rings {:.2f}/{:.2f}, rates {}/{}, centre {:.2f},{:.2f} ({}); {} uploads",
             width, height, eye, f.level, f.inner, f.middle, RateName(f.middle_rate), RateName(f.outer_rate), f.u[eye],
             f.v[eye], f.gaze ? "gaze" : "fixed", s_uploads);
  }
}

} // namespace PSXRFoveationVK
