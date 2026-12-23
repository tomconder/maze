#define VMA_STATIC_VULKAN_FUNCTIONS  0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#define VMA_IMPLEMENTATION
#include "gpumemory.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstring>

namespace skeleton {

namespace {

constexpr uint32_t     bytesPerTexel = 4;
constexpr uint64_t     fenceTimeout  = UINT64_MAX;
constexpr VkDeviceSize minStaging    = 1U << 20;

VkImageMemoryBarrier2 imageBarrier(VkImage image, uint32_t layers,
                                   VkImageLayout from, VkImageLayout to,
                                   VkPipelineStageFlags2 srcStage,
                                   VkAccessFlags2        srcAccess,
                                   VkPipelineStageFlags2 dstStage,
                                   VkAccessFlags2        dstAccess) {
    VkImageMemoryBarrier2 barrier{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
    barrier.srcStageMask        = srcStage;
    barrier.srcAccessMask       = srcAccess;
    barrier.dstStageMask        = dstStage;
    barrier.dstAccessMask       = dstAccess;
    barrier.oldLayout           = from;
    barrier.newLayout           = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image               = image;
    barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers };
    return barrier;
}

void cmdBarrier(VkCommandBuffer              commandBuffer,
                const VkImageMemoryBarrier2& barrier) {
    VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers    = &barrier;
    vkCmdPipelineBarrier2(commandBuffer, &dependency);
}

VkBufferImageCopy copyRegion(const Image& image) {
    VkBufferImageCopy region{};
    region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, image.layers };
    region.imageExtent      = { image.extent.width, image.extent.height, 1 };
    return region;
}

}  // namespace

GpuMemory::GpuMemory(VkInstance instance, VkPhysicalDevice physical,
                     VkDevice device, VkQueue queue, uint32_t queueFamily) :
    device_(device), queue_(queue), queueFamily_(queueFamily) {
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical, &properties);
    uniformAlignment_    = properties.limits.minUniformBufferOffsetAlignment;
    timestampPeriod_     = properties.limits.timestampPeriod;
    uint32_t familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount,
                                             families.data());
    timestampBits_ = families[queueFamily].timestampValidBits;
    VmaVulkanFunctions functions{};
    functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    functions.vkGetDeviceProcAddr   = vkGetDeviceProcAddr;

    VmaAllocatorCreateInfo info{};
    info.instance         = instance;
    info.physicalDevice   = physical;
    info.device           = device;
    info.vulkanApiVersion = VK_API_VERSION_1_3;
    info.pVulkanFunctions = &functions;
    vmaCreateAllocator(&info, &allocator_);

    VkCommandPoolCreateInfo poolInfo{
        VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO
    };
    poolInfo.flags            = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT |
                                VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = queueFamily;
    vkCreateCommandPool(device_, &poolInfo, nullptr, &pool_);

    VkFenceCreateInfo fenceInfo{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    vkCreateFence(device_, &fenceInfo, nullptr, &fence_);
}

GpuMemory::~GpuMemory() {
    destroy(staging_);
    destroy(readback_);
    if (liveAllocations() != 0) {
        spdlog::error("{} GPU allocations leaked", liveAllocations());
    }
    vkDestroyFence(device_, fence_, nullptr);
    vkDestroyCommandPool(device_, pool_, nullptr);
    vmaDestroyAllocator(allocator_);
}

Buffer GpuMemory::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                               MemoryKind kind) {
    VkBufferCreateInfo bufferInfo{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bufferInfo.size  = size;
    bufferInfo.usage = usage;

    VmaAllocationCreateInfo allocationInfo{};
    allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
    if (kind == MemoryKind::Staging) {
        allocationInfo.flags =
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
            VMA_ALLOCATION_CREATE_MAPPED_BIT;
    }
    if (kind == MemoryKind::Readback) {
        allocationInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                               VMA_ALLOCATION_CREATE_MAPPED_BIT;
    }

    Buffer            buffer;
    VmaAllocationInfo result{};
    vmaCreateBuffer(allocator_, &bufferInfo, &allocationInfo, &buffer.buffer,
                    &buffer.allocation, &result);
    buffer.size   = size;
    buffer.mapped = result.pMappedData;
    return buffer;
}

void GpuMemory::destroy(Buffer& buffer) {
    if (buffer.buffer == VK_NULL_HANDLE) {
        return;
    }
    vmaDestroyBuffer(allocator_, buffer.buffer, buffer.allocation);
    buffer = {};
}

Image GpuMemory::createImage(VkExtent2D extent, VkFormat format,
                             uint32_t layers, VkImageViewType viewType,
                             ImageUse use) {
    VkImageCreateInfo imageInfo{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    if (viewType == VK_IMAGE_VIEW_TYPE_CUBE ||
        viewType == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) {
        imageInfo.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    }
    imageInfo.format      = format;
    imageInfo.extent      = { extent.width, extent.height, 1 };
    imageInfo.mipLevels   = 1;
    imageInfo.arrayLayers = layers;
    imageInfo.samples     = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling      = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage =
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (use == ImageUse::Target) {
        imageInfo.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo allocationInfo{};
    allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;

    Image image;
    image.extent = extent;
    image.format = format;
    image.layers = layers;
    vmaCreateImage(allocator_, &imageInfo, &allocationInfo, &image.image,
                   &image.allocation, nullptr);

    VkImageViewCreateInfo viewInfo{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    viewInfo.image            = image.image;
    viewInfo.viewType         = viewType;
    viewInfo.format           = format;
    viewInfo.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers };
    vkCreateImageView(device_, &viewInfo, nullptr, &image.view);
    return image;
}

VkImageView GpuMemory::createLayerView(const Image& image, uint32_t layer) {
    VkImageViewCreateInfo viewInfo{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    viewInfo.image            = image.image;
    viewInfo.viewType         = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format           = image.format;
    viewInfo.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1 };
    VkImageView view          = VK_NULL_HANDLE;
    vkCreateImageView(device_, &viewInfo, nullptr, &view);
    return view;
}

void GpuMemory::destroy(VkImageView& view) {
    vkDestroyImageView(device_, view, nullptr);
    view = VK_NULL_HANDLE;
}

Image GpuMemory::createDepthImage(VkExtent2D extent, VkFormat format) {
    VkImageCreateInfo imageInfo{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    imageInfo.imageType     = VK_IMAGE_TYPE_2D;
    imageInfo.format        = format;
    imageInfo.extent        = { extent.width, extent.height, 1 };
    imageInfo.mipLevels     = 1;
    imageInfo.arrayLayers   = 1;
    imageInfo.samples       = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling        = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage         = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                              VK_IMAGE_USAGE_SAMPLED_BIT |
                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo allocationInfo{};
    allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;

    Image image;
    image.extent = extent;
    image.format = format;
    vmaCreateImage(allocator_, &imageInfo, &allocationInfo, &image.image,
                   &image.allocation, nullptr);

    VkImageViewCreateInfo viewInfo{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    viewInfo.image            = image.image;
    viewInfo.viewType         = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format           = format;
    viewInfo.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
    vkCreateImageView(device_, &viewInfo, nullptr, &image.view);
    return image;
}

void GpuMemory::destroy(Image& image) {
    if (image.image == VK_NULL_HANDLE) {
        return;
    }
    vkDestroyImageView(device_, image.view, nullptr);
    vmaDestroyImage(allocator_, image.image, image.allocation);
    image = {};
}

void GpuMemory::growStaging(VkDeviceSize size) {
    if (staging_.size >= size) {
        return;
    }
    destroy(staging_);
    staging_ =
        createBuffer(std::max(size, minStaging),
                     VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemoryKind::Staging);
}

void GpuMemory::submitAndWait(
    const std::function<void(VkCommandBuffer)>& record) {
    VkCommandBufferAllocateInfo allocate{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO
    };
    allocate.commandPool          = pool_;
    allocate.level                = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount   = 1;
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(device_, &allocate, &commandBuffer);

    VkCommandBufferBeginInfo begin{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO
    };
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commandBuffer, &begin);
    record(commandBuffer);
    vkEndCommandBuffer(commandBuffer);

    VkCommandBufferSubmitInfo commands{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO
    };
    commands.commandBuffer = commandBuffer;
    VkSubmitInfo2 submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO_2 };
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos    = &commands;
    vkQueueSubmit2(queue_, 1, &submit, fence_);
    vkWaitForFences(device_, 1, &fence_, VK_TRUE, fenceTimeout);
    vkResetFences(device_, 1, &fence_);
    vkFreeCommandBuffers(device_, pool_, 1, &commandBuffer);
}

void GpuMemory::upload(const Buffer&              destination,
                       std::span<const std::byte> data) {
    growStaging(data.size());
    std::memcpy(staging_.mapped, data.data(), data.size());
    vmaFlushAllocation(allocator_, staging_.allocation, 0, data.size());
    submitAndWait([&](VkCommandBuffer commandBuffer) {
        const VkBufferCopy region{ 0, 0, data.size() };
        vkCmdCopyBuffer(commandBuffer, staging_.buffer, destination.buffer, 1,
                        &region);
    });
}

void GpuMemory::upload(const Image&               destination,
                       std::span<const std::byte> data) {
    growStaging(data.size());
    std::memcpy(staging_.mapped, data.data(), data.size());
    vmaFlushAllocation(allocator_, staging_.allocation, 0, data.size());
    submitAndWait([&](VkCommandBuffer commandBuffer) {
        cmdBarrier(commandBuffer,
                   imageBarrier(destination.image, destination.layers,
                                VK_IMAGE_LAYOUT_UNDEFINED,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                VK_PIPELINE_STAGE_2_NONE, 0,
                                VK_PIPELINE_STAGE_2_COPY_BIT,
                                VK_ACCESS_2_TRANSFER_WRITE_BIT));
        const VkBufferImageCopy region = copyRegion(destination);
        vkCmdCopyBufferToImage(
            commandBuffer, staging_.buffer, destination.image,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        cmdBarrier(commandBuffer,
                   imageBarrier(destination.image, destination.layers,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                VK_PIPELINE_STAGE_2_COPY_BIT,
                                VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT));
    });
}

void GpuMemory::download(const Buffer& source, std::span<std::byte> out) {
    if (readback_.size < out.size()) {
        destroy(readback_);
        readback_ = createBuffer(std::max<VkDeviceSize>(out.size(), minStaging),
                                 VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                 MemoryKind::Readback);
    }
    submitAndWait([&](VkCommandBuffer commandBuffer) {
        const VkBufferCopy region{ 0, 0, out.size() };
        vkCmdCopyBuffer(commandBuffer, source.buffer, readback_.buffer, 1,
                        &region);
    });
    vmaInvalidateAllocation(allocator_, readback_.allocation, 0, out.size());
    std::memcpy(out.data(), readback_.mapped, out.size());
}

void GpuMemory::download(const Image& source, std::span<std::byte> out) {
    if (readback_.size < out.size()) {
        destroy(readback_);
        readback_ = createBuffer(std::max<VkDeviceSize>(out.size(), minStaging),
                                 VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                 MemoryKind::Readback);
    }
    submitAndWait([&](VkCommandBuffer commandBuffer) {
        cmdBarrier(commandBuffer,
                   imageBarrier(source.image, source.layers,
                                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0,
                                VK_PIPELINE_STAGE_2_COPY_BIT,
                                VK_ACCESS_2_TRANSFER_READ_BIT));
        const VkBufferImageCopy region = copyRegion(source);
        vkCmdCopyImageToBuffer(commandBuffer, source.image,
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               readback_.buffer, 1, &region);
        cmdBarrier(commandBuffer,
                   imageBarrier(source.image, source.layers,
                                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                VK_PIPELINE_STAGE_2_COPY_BIT, 0,
                                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT));
    });
    vmaInvalidateAllocation(allocator_, readback_.allocation, 0, out.size());
    std::memcpy(out.data(), readback_.mapped, out.size());
}

void GpuMemory::flush(const Buffer& buffer, VkDeviceSize offset,
                      VkDeviceSize size) {
    vmaFlushAllocation(allocator_, buffer.allocation, offset, size);
}

uint32_t GpuMemory::liveAllocations() const {
    VmaTotalStatistics statistics{};
    vmaCalculateStatistics(allocator_, &statistics);
    const uint32_t own = (staging_.buffer != VK_NULL_HANDLE ? 1U : 0U) +
                         (readback_.buffer != VK_NULL_HANDLE ? 1U : 0U);
    return statistics.total.statistics.allocationCount - own;
}

}  // namespace skeleton
