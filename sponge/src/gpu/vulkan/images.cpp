#include "gpu/vulkan/images.hpp"

#include "gpu/vulkan/resources.hpp"
#include "logging/log.hpp"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace sponge::gpu::vulkan {

namespace {

// The offset of a level in the staging buffer. Texel blocks are at most 16
// bytes.
constexpr VkDeviceSize levelAlignment = 16;

struct ImageTable {
    std::mutex                                mutex;
    std::unordered_map<uint32_t, Image>       images;
    uint32_t                                  next = 1;
    std::unordered_map<uint32_t, Framebuffer> framebuffers;
    uint32_t                                  nextFramebuffer = 1;
    // The ids of the views of one level and layer, by layerKey().
    std::unordered_map<uint64_t, uint32_t> layerViews;
};

constexpr uint32_t layerBits = 24;
uint64_t           layerKey(const uint32_t parent, const uint32_t level,
                            const uint32_t layer) {
    return (static_cast<uint64_t>(parent) << 32) |
           (static_cast<uint64_t>(level) << layerBits) | layer;
}

// Never destroyed, for the same reason as the buffer tables.
ImageTable& table() {
    static ImageTable& instance = *new ImageTable;
    return instance;
}

void release(const Image& image) {
    auto& s = state();
    vkDestroyImageView(s.device.device, image.view, nullptr);
    if (image.parent != 0) {
        return;
    }
    vkDestroySampler(s.device.device, image.sampler, nullptr);
    vmaDestroyImage(s.allocator, image.handle, image.allocation);
}

VkSampler createSampler(const Filtering filtering, const uint32_t levels) {
    VkSamplerCreateInfo info{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    const bool          exact   = filtering == Filtering::Exact;
    const bool          nearest = filtering != Filtering::Smooth;
    info.magFilter    = nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    info.minFilter    = info.magFilter;
    info.mipmapMode   = nearest ? VK_SAMPLER_MIPMAP_MODE_NEAREST :
                                  VK_SAMPLER_MIPMAP_MODE_LINEAR;
    const auto mode   = exact ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE :
                                VK_SAMPLER_ADDRESS_MODE_REPEAT;
    info.addressModeU = mode;
    info.addressModeV = mode;
    info.addressModeW = mode;
    info.maxLod       = nearest ? 0.F : static_cast<float>(levels);

    VkSampler sampler = VK_NULL_HANDLE;
    vkCreateSampler(state().device.device, &info, nullptr, &sampler);
    return sampler;
}

VkSampler createSampler(const SamplerSpec& spec, const VkFormat format,
                        const uint32_t levels) {
    VkSamplerCreateInfo info{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    info.magFilter    = spec.filter;
    info.minFilter    = spec.filter;
    info.mipmapMode   = spec.filter == VK_FILTER_LINEAR ?
                            VK_SAMPLER_MIPMAP_MODE_LINEAR :
                            VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = spec.address;
    info.addressModeV = spec.address;
    info.addressModeW = spec.address;
    info.maxLod       = levels > 1 ? static_cast<float>(levels) : 0.F;

    VkSamplerCustomBorderColorCreateInfoEXT border{
        VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT
    };
    if (spec.address == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER) {
        border.format = format;
        for (size_t i = 0; i < spec.border.size(); i++) {
            border.customBorderColor.float32[i] = spec.border[i];
        }
        info.borderColor = VK_BORDER_COLOR_FLOAT_CUSTOM_EXT;
        info.pNext       = &border;
    }

    VkSampler sampler = VK_NULL_HANDLE;
    vkCreateSampler(state().device.device, &info, nullptr, &sampler);
    return sampler;
}

}  // namespace

void submitOnce(const std::function<void(VkCommandBuffer)>& record) {
    auto& s = state();

    VkCommandPoolCreateInfo poolInfo{
        VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO
    };
    poolInfo.flags            = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    poolInfo.queueFamilyIndex = s.queueFamily;
    VkCommandPool pool        = VK_NULL_HANDLE;
    vkCreateCommandPool(s.device.device, &poolInfo, nullptr, &pool);

    VkCommandBufferAllocateInfo allocate{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO
    };
    allocate.commandPool        = pool;
    allocate.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    VkCommandBuffer commands    = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(s.device.device, &allocate, &commands);

    VkCommandBufferBeginInfo begin{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO
    };
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commands, &begin);
    record(commands);
    vkEndCommandBuffer(commands);

    VkFenceCreateInfo fenceInfo{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkFence           fence = VK_NULL_HANDLE;
    vkCreateFence(s.device.device, &fenceInfo, nullptr, &fence);

    VkCommandBufferSubmitInfo commandInfo{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO
    };
    commandInfo.commandBuffer = commands;
    VkSubmitInfo2 submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO_2 };
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos    = &commandInfo;
    {
        const std::scoped_lock lock(s.queueMutex);
        vkQueueSubmit2(s.queue, 1, &submit, fence);
    }
    vkWaitForFences(s.device.device, 1, &fence, VK_TRUE, UINT64_MAX);

    vkDestroyFence(s.device.device, fence, nullptr);
    vkDestroyCommandPool(s.device.device, pool, nullptr);
}

uint32_t createTexture2D(const VkFormat                   format,
                         const std::span<const LevelData> levels,
                         const Filtering                  filtering) {
    if (levels.empty()) {
        return 0;
    }
    auto& s = state();

    Image image;
    image.format = format;
    image.width  = levels[0].width;
    image.height = levels[0].height;
    image.levels = static_cast<uint32_t>(levels.size());

    VkImageCreateInfo info{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    info.imageType   = VK_IMAGE_TYPE_2D;
    info.format      = format;
    info.extent      = { image.width, image.height, 1 };
    info.mipLevels   = image.levels;
    info.arrayLayers = 1;
    info.samples     = VK_SAMPLE_COUNT_1_BIT;
    info.tiling      = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (vmaCreateImage(s.allocator, &info, &allocation, &image.handle,
                       &image.allocation, nullptr) != VK_SUCCESS) {
        SPONGE_GPU_ERROR("Image {}x{} failed", image.width, image.height);
        return 0;
    }

    VkImageViewCreateInfo viewInfo{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    viewInfo.image            = image.handle;
    viewInfo.viewType         = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format           = format;
    viewInfo.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, image.levels, 0,
                                  1 };
    vkCreateImageView(s.device.device, &viewInfo, nullptr, &image.view);
    image.sampler = createSampler(filtering, image.levels);

    // One staging buffer holds every level.
    std::vector<VkBufferImageCopy> copies;
    VkDeviceSize                   size = 0;
    for (uint32_t level = 0; level < image.levels; level++) {
        VkBufferImageCopy copy{};
        copy.bufferOffset     = size;
        copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1 };
        copy.imageExtent = { levels[level].width, levels[level].height, 1 };
        copies.push_back(copy);
        size += (levels[level].bytes.size() + levelAlignment - 1) /
                levelAlignment * levelAlignment;
    }
    const uint32_t staging =
        createBuffer(VK_BUFFER_USAGE_TRANSFER_SRC_BIT, nullptr, size);
    Buffer stagingBuffer;
    if (!findBuffer(staging, stagingBuffer)) {
        release(image);
        return 0;
    }
    for (uint32_t level = 0; level < image.levels; level++) {
        std::memcpy(static_cast<uint8_t*>(stagingBuffer.mapped) +
                        copies[level].bufferOffset,
                    levels[level].bytes.data(), levels[level].bytes.size());
    }
    vmaFlushAllocation(s.allocator, stagingBuffer.allocation, 0, size);

    submitOnce([&](const VkCommandBuffer commands) {
        VkImageMemoryBarrier2 barrier{
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2
        };
        barrier.image               = image.handle;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, image.levels,
                                     0, 1 };
        VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers    = &barrier;

        barrier.srcStageMask  = VK_PIPELINE_STAGE_2_NONE;
        barrier.dstStageMask  = VK_PIPELINE_STAGE_2_COPY_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        vkCmdPipelineBarrier2(commands, &dependency);

        vkCmdCopyBufferToImage(commands, stagingBuffer.handle, image.handle,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               static_cast<uint32_t>(copies.size()),
                               copies.data());

        barrier.srcStageMask  = VK_PIPELINE_STAGE_2_COPY_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.dstStageMask  = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        barrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier2(commands, &dependency);
    });
    destroyBuffer(staging);
    image.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    const std::scoped_lock lock(table().mutex);
    table().images.emplace(table().next, image);
    return table().next++;
}

VkFormat vkColorFormat(const ColorFormat format) {
    switch (format) {
        case ColorFormat::R16F:
            return VK_FORMAT_R16_SFLOAT;
        case ColorFormat::Rg16F:
            return VK_FORMAT_R16G16_SFLOAT;
        case ColorFormat::Rgb16F:
        case ColorFormat::Rgba16F:
            return VK_FORMAT_R16G16B16A16_SFLOAT;
        case ColorFormat::Rgba32F:
            return VK_FORMAT_R32G32B32A32_SFLOAT;
    }
    return VK_FORMAT_R16G16B16A16_SFLOAT;
}

VkFormat vkDepthFormat(const DepthFormat format) {
    return format == DepthFormat::None ? VK_FORMAT_UNDEFINED :
                                         VK_FORMAT_D32_SFLOAT;
}

namespace {

// Gives a new attachment contents and the layout a shader samples it in, so a
// pass that never drew into it still reads zero colour or far depth.
void settle(const uint32_t id) {
    Image image;
    if (!findImage(id, image)) {
        return;
    }
    const bool color = image.aspect == VK_IMAGE_ASPECT_COLOR_BIT;
    submitOnce([&](const VkCommandBuffer commands) {
        transition(commands, id, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        const VkImageSubresourceRange range{ image.aspect, 0, image.levels, 0,
                                             image.layers };
        if (color) {
            const VkClearColorValue zero{};
            vkCmdClearColorImage(commands, image.handle,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1,
                                 &range);
        } else {
            const VkClearDepthStencilValue far{ 1.F, 0 };
            vkCmdClearDepthStencilImage(commands, image.handle,
                                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                        &far, 1, &range);
        }
        transition(commands, id,
                   color ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL :
                           VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    });
}

}  // namespace

uint32_t createAttachment(const AttachmentKind kind, const VkFormat format,
                          const uint32_t width, const uint32_t height,
                          const Filtering filtering) {
    auto&      s     = state();
    const bool color = kind == AttachmentKind::Color;

    Image image;
    image.format = format;
    image.width  = width;
    image.height = height;
    image.aspect =
        color ? VK_IMAGE_ASPECT_COLOR_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;

    VkImageCreateInfo info{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    info.imageType   = VK_IMAGE_TYPE_2D;
    info.format      = format;
    info.extent      = { width, height, 1 };
    info.mipLevels   = 1;
    info.arrayLayers = 1;
    info.samples     = VK_SAMPLE_COUNT_1_BIT;
    info.tiling      = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                 (color ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT :
                          VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (vmaCreateImage(s.allocator, &info, &allocation, &image.handle,
                       &image.allocation, nullptr) != VK_SUCCESS) {
        SPONGE_GPU_ERROR("Attachment {}x{} failed", width, height);
        return 0;
    }

    VkImageViewCreateInfo viewInfo{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    viewInfo.image            = image.handle;
    viewInfo.viewType         = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format           = format;
    viewInfo.subresourceRange = { image.aspect, 0, 1, 0, 1 };
    vkCreateImageView(s.device.device, &viewInfo, nullptr, &image.view);
    image.sampler = createSampler(color ? filtering : Filtering::Exact, 1);

    uint32_t id = 0;
    {
        const std::scoped_lock lock(table().mutex);
        id = table().next++;
        table().images.emplace(id, image);
    }
    settle(id);
    return id;
}

uint32_t createLayeredImage(const LayeredInfo& layered) {
    auto& s = state();

    Image image;
    image.format = layered.format;
    image.width  = layered.width;
    image.height = layered.height;
    image.levels = layered.levels;
    image.layers = layered.layers;

    const bool        cube = layered.viewType == VK_IMAGE_VIEW_TYPE_CUBE ||
                             layered.viewType == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
    VkImageCreateInfo info{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    info.flags       = cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
    info.imageType   = VK_IMAGE_TYPE_2D;
    info.format      = layered.format;
    info.extent      = { layered.width, layered.height, 1 };
    info.mipLevels   = layered.levels;
    info.arrayLayers = layered.layers;
    info.samples     = VK_SAMPLE_COUNT_1_BIT;
    info.tiling      = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | layered.extraUsage;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (vmaCreateImage(s.allocator, &info, &allocation, &image.handle,
                       &image.allocation, nullptr) != VK_SUCCESS) {
        SPONGE_GPU_ERROR("Image {}x{}x{} failed", layered.width, layered.height,
                         layered.layers);
        return 0;
    }

    VkImageViewCreateInfo viewInfo{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    viewInfo.image            = image.handle;
    viewInfo.viewType         = layered.viewType;
    viewInfo.format           = layered.format;
    viewInfo.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, image.levels, 0,
                                  image.layers };
    vkCreateImageView(s.device.device, &viewInfo, nullptr, &image.view);
    image.sampler =
        createSampler(layered.sampler, layered.format, layered.levels);

    uint32_t id = 0;
    {
        const std::scoped_lock lock(table().mutex);
        id = table().next++;
        table().images.emplace(id, image);
    }
    settle(id);
    return id;
}

uint32_t createLayerView(const uint32_t parent, const uint32_t level,
                         const uint32_t layer) {
    auto&                  s = state();
    const std::scoped_lock lock(table().mutex);

    const uint64_t key   = layerKey(parent, level, layer);
    const auto     known = table().layerViews.find(key);
    if (known != table().layerViews.end()) {
        return known->second;
    }
    const auto found = table().images.find(parent);
    if (found == table().images.end()) {
        return 0;
    }

    Image view     = found->second;
    view.parent    = parent;
    view.baseLevel = level;
    view.baseLayer = layer;
    view.width     = std::max(1U, found->second.width >> level);
    view.height    = std::max(1U, found->second.height >> level);
    view.levels    = 1;
    view.layers    = 1;
    view.view      = VK_NULL_HANDLE;

    VkImageViewCreateInfo viewInfo{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    viewInfo.image            = view.handle;
    viewInfo.viewType         = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format           = view.format;
    viewInfo.subresourceRange = { view.aspect, level, 1, layer, 1 };
    vkCreateImageView(s.device.device, &viewInfo, nullptr, &view.view);

    const uint32_t id = table().next++;
    table().images.emplace(id, view);
    table().layerViews.emplace(key, id);
    return id;
}

void markLayout(const uint32_t id, const VkImageLayout layout) {
    const std::scoped_lock lock(table().mutex);
    const auto             found = table().images.find(id);
    if (found != table().images.end()) {
        found->second.layout = layout;
    }
}

void updateFramebuffer(const uint32_t id, const Framebuffer& framebuffer) {
    const std::scoped_lock lock(table().mutex);
    table().framebuffers[id] = framebuffer;
}

namespace {

// What a layout writes, for the source of a barrier. A layout that only reads
// needs an execution dependency and no memory dependency.
VkAccessFlags2 writeAccess(const VkImageLayout layout) {
    switch (layout) {
        case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
            return VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        case VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL:
            return VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
            return VK_ACCESS_2_TRANSFER_WRITE_BIT;
        case VK_IMAGE_LAYOUT_GENERAL:
            return VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        default:
            return VK_ACCESS_2_NONE;
    }
}

// What a layout does, for the destination of a barrier.
VkAccessFlags2 useAccess(const VkImageLayout layout) {
    switch (layout) {
        case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
            return VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                   VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        case VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL:
            return VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                   VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
        case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:
            return VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
            return VK_ACCESS_2_TRANSFER_READ_BIT;
        case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
            return VK_ACCESS_2_TRANSFER_WRITE_BIT;
        case VK_IMAGE_LAYOUT_GENERAL:
            return VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                   VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        default:
            return VK_ACCESS_2_NONE;
    }
}

}  // namespace

void transition(const VkCommandBuffer commands, const uint32_t id,
                const VkImageLayout layout) {
    Image image;
    {
        const std::scoped_lock lock(table().mutex);
        auto                   found = table().images.find(id);
        if (found == table().images.end()) {
            return;
        }
        // A view moves with the image it shows.
        if (found->second.parent != 0) {
            found = table().images.find(found->second.parent);
        }
        if (found == table().images.end() || found->second.layout == layout) {
            return;
        }
        image                = found->second;
        found->second.layout = layout;
    }

    VkImageMemoryBarrier2 barrier{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
    barrier.srcStageMask        = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.srcAccessMask       = writeAccess(image.layout);
    barrier.dstStageMask        = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.dstAccessMask       = useAccess(layout);
    barrier.oldLayout           = image.layout;
    barrier.newLayout           = layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image               = image.handle;
    barrier.subresourceRange    = { image.aspect, 0, image.levels, 0,
                                    image.layers };
    VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers    = &barrier;
    vkCmdPipelineBarrier2(commands, &dependency);
}

uint32_t createFramebuffer(const Framebuffer& framebuffer) {
    const std::scoped_lock lock(table().mutex);
    table().framebuffers.emplace(table().nextFramebuffer, framebuffer);
    return table().nextFramebuffer++;
}

bool findFramebuffer(const uint32_t id, Framebuffer& out) {
    const std::scoped_lock lock(table().mutex);
    const auto             found = table().framebuffers.find(id);
    if (found == table().framebuffers.end()) {
        return false;
    }
    out = found->second;
    return true;
}

void destroyFramebuffer(const uint32_t id) {
    const std::scoped_lock lock(table().mutex);
    table().framebuffers.erase(id);
}

bool findImage(const uint32_t id, Image& out) {
    const std::scoped_lock lock(table().mutex);
    const auto             found = table().images.find(id);
    if (found == table().images.end()) {
        return false;
    }
    out = found->second;
    // A view has the layout of its image.
    if (out.parent != 0) {
        const auto parent = table().images.find(out.parent);
        if (parent != table().images.end()) {
            out.layout = parent->second.layout;
        }
    }
    return true;
}

void destroyImage(const uint32_t id) {
    Image image;
    {
        const std::scoped_lock lock(table().mutex);
        const auto             found = table().images.find(id);
        if (found == table().images.end()) {
            return;
        }
        image = found->second;
        table().images.erase(found);
        // The views of an image go with it. A view that goes alone leaves the
        // table of views.
        std::erase_if(table().layerViews, [&](const auto& entry) {
            return entry.second == id || (entry.first >> 32) == id;
        });
        for (auto entry = table().images.begin();
             entry != table().images.end();) {
            if (entry->second.parent != id) {
                ++entry;
                continue;
            }
            release(entry->second);
            entry = table().images.erase(entry);
        }
    }
    release(image);
}

void destroyAllImages() {
    const std::scoped_lock lock(table().mutex);
    for (const auto& entry : table().images) {
        release(entry.second);
    }
    table().images.clear();
    table().framebuffers.clear();
    table().layerViews.clear();
}

}  // namespace sponge::gpu::vulkan
