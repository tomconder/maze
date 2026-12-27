#include "gpu/readback.hpp"

#include "gpu/vulkan/dynamicstate.hpp"
#include "gpu/vulkan/images.hpp"
#include "gpu/vulkan/targets.hpp"
#include "logging/log.hpp"

#include <glm/gtc/packing.hpp>

#include <cstring>

namespace sponge::gpu {

namespace {

namespace vk = vulkan;

constexpr float byteMax = 255.F;

// A buffer the CPU reads after the GPU wrote it.
struct HostBuffer {
    VkBuffer      handle     = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    void*         mapped     = nullptr;
};

bool makeHostBuffer(const VkDeviceSize size, HostBuffer& out) {
    VkBufferCreateInfo info{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    info.size  = size;
    info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;

    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_AUTO;
    allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                       VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo result{};
    if (vmaCreateBuffer(vk::state().allocator, &info, &allocation, &out.handle,
                        &out.allocation, &result) != VK_SUCCESS) {
        SPONGE_GPU_ERROR("Readback buffer of {} bytes failed", size);
        return false;
    }
    out.mapped = result.pMappedData;
    return true;
}

void freeHostBuffer(const HostBuffer& buffer) {
    vmaDestroyBuffer(vk::state().allocator, buffer.handle, buffer.allocation);
}

// Makes the copy visible to the CPU.
void hostBarrier(const VkCommandBuffer commands) {
    VkMemoryBarrier2 barrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
    barrier.srcStageMask  = VK_PIPELINE_STAGE_2_COPY_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.dstStageMask  = VK_PIPELINE_STAGE_2_HOST_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers    = &barrier;
    vk::state().dispatch.cmdPipelineBarrier2KHR(commands, &dependency);
}

// A barrier for the layout change of the swapchain image.
void swapchainBarrier(const VkCommandBuffer commands, const VkImage image,
                      const VkImageLayout from, const VkImageLayout to) {
    const bool            reading = to == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkImageMemoryBarrier2 barrier{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
    barrier.srcStageMask = reading ?
                               VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT :
                               VK_PIPELINE_STAGE_2_COPY_BIT;
    barrier.srcAccessMask =
        reading ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : VK_ACCESS_2_NONE;
    barrier.dstStageMask  = reading ?
                                VK_PIPELINE_STAGE_2_COPY_BIT :
                                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    barrier.dstAccessMask = reading ?
                                VK_ACCESS_2_TRANSFER_READ_BIT :
                                VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                                    VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.oldLayout     = from;
    barrier.newLayout     = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image               = image;
    barrier.subresourceRange    = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers    = &barrier;
    vk::state().dispatch.cmdPipelineBarrier2KHR(commands, &dependency);
}

// The channels and the bytes of one channel, for a format a texture can have.
struct TexelLayout {
    uint32_t channels = 0;
    bool     half     = false;
};

TexelLayout layoutOf(const VkFormat format) {
    switch (format) {
        case VK_FORMAT_R16_SFLOAT:
            return { 1, true };
        case VK_FORMAT_R16G16_SFLOAT:
            return { 2, true };
        case VK_FORMAT_R16G16B16A16_SFLOAT:
            return { 4, true };
        case VK_FORMAT_R32G32B32A32_SFLOAT:
            return { 4, false };
        default:
            return {};
    }
}

}  // namespace

Image readTexture(const TextureHandle texture) {
    vk::Image image;
    if (!vk::findImage(texture.id, image) ||
        image.aspect != VK_IMAGE_ASPECT_COLOR_BIT) {
        SPONGE_GPU_ERROR("Readback of texture {} failed", texture.id);
        return {};
    }
    const TexelLayout texel = layoutOf(image.format);
    if (texel.channels == 0) {
        SPONGE_GPU_ERROR("Readback of format {} is not supported",
                         static_cast<int>(image.format));
        return {};
    }
    const size_t texels = static_cast<size_t>(image.width) * image.height;
    const size_t stride =
        static_cast<size_t>(texel.channels) * (texel.half ? 2U : 4U);
    HostBuffer buffer;
    if (!makeHostBuffer(texels * stride, buffer)) {
        return {};
    }

    const vk::Suspended   suspended = vk::suspendRendering();
    const VkCommandBuffer commands  = vk::frameCommands();
    vk::transition(commands, texture.id, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy copy{};
    copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, image.baseLevel,
                              image.baseLayer, 1 };
    copy.imageExtent      = { image.width, image.height, 1 };
    vkCmdCopyImageToBuffer(commands, image.handle,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer.handle,
                           1, &copy);
    vk::transition(commands, texture.id,
                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    hostBarrier(commands);
    vk::flushFrame();
    vk::resumeRendering(suspended);
    vk::recordDynamicState();
    vmaInvalidateAllocation(vk::state().allocator, buffer.allocation, 0,
                            VK_WHOLE_SIZE);

    // Missing channels read as 0.
    constexpr size_t rgb = 3;
    Image result{ image.width, image.height, std::vector<float>(texels * rgb) };
    const auto* bytes = static_cast<const uint8_t*>(buffer.mapped);
    for (size_t i = 0; i < texels; i++) {
        for (uint32_t channel = 0; channel < rgb; channel++) {
            if (channel >= texel.channels) {
                continue;
            }
            const uint8_t* source = bytes + i * stride;
            if (texel.half) {
                uint16_t value = 0;
                std::memcpy(&value, source + channel * 2U, sizeof(value));
                result.rgb[i * rgb + channel] = glm::unpackHalf1x16(value);
                continue;
            }
            std::memcpy(&result.rgb[i * rgb + channel], source + channel * 4U,
                        sizeof(float));
        }
    }
    freeHostBuffer(buffer);
    return result;
}

Image readBackBuffer() {
    auto& s = vk::state();

    const vk::Suspended suspended = vk::suspendRendering();
    // The image has no content before a pass wrote it.
    if (!s.backbufferWritten) {
        if (!vk::beginBackbufferRendering(nullptr)) {
            return {};
        }
        vk::endRendering();
    }
    const VkExtent2D extent = s.swapchain.handle.extent;
    const size_t     texels = static_cast<size_t>(extent.width) * extent.height;
    constexpr size_t stride = 4;
    HostBuffer       buffer;
    if (!makeHostBuffer(texels * stride, buffer)) {
        vk::resumeRendering(suspended);
        return {};
    }

    const VkCommandBuffer commands = vk::frameCommands();
    const VkImage         image    = s.swapchain.images[s.imageIndex];
    swapchainBarrier(commands, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy copy{};
    copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    copy.imageExtent      = { extent.width, extent.height, 1 };
    vkCmdCopyImageToBuffer(commands, image,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer.handle,
                           1, &copy);
    swapchainBarrier(commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    hostBarrier(commands);
    vk::flushFrame();
    vk::resumeRendering(suspended);
    vk::recordDynamicState();
    vmaInvalidateAllocation(s.allocator, buffer.allocation, 0, VK_WHOLE_SIZE);

    // The swapchain image has row 0 at the top and the format is BGRA. The
    // result has row 0 at the bottom.
    constexpr size_t rgb = 3;
    Image            result{ extent.width, extent.height,
                             std::vector<float>(texels * rgb) };
    const auto*      bytes = static_cast<const uint8_t*>(buffer.mapped);
    for (size_t row = 0; row < extent.height; row++) {
        const size_t outRow = extent.height - 1 - row;
        for (size_t column = 0; column < extent.width; column++) {
            const uint8_t* source =
                bytes + (row * extent.width + column) * stride;
            float* target = &result.rgb[(outRow * extent.width + column) * rgb];
            target[0]     = static_cast<float>(source[2]) / byteMax;
            target[1]     = static_cast<float>(source[1]) / byteMax;
            target[2]     = static_cast<float>(source[0]) / byteMax;
        }
    }
    freeHostBuffer(buffer);
    return result;
}

}  // namespace sponge::gpu
