#pragma once

#include <vulkan/vulkan.h>

#include <vma/vk_mem_alloc.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>

namespace skeleton {

enum class MemoryKind {
    DeviceLocal,  // GPU only. Fill it with GpuMemory::upload.
    Staging,      // Host writable, mapped.
    Readback,     // Host readable, mapped.
};

enum class ImageUse {
    Target,   // Sampled, colour attachment, copy source and destination.
    Texture,  // Sampled and copy destination. For compressed formats.
};

struct Buffer {
    VkBuffer      buffer     = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkDeviceSize  size       = 0;
    void*         mapped     = nullptr;
};

struct Image {
    VkImage       image      = VK_NULL_HANDLE;
    VkImageView   view       = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkExtent2D    extent{};
    VkFormat      format = VK_FORMAT_UNDEFINED;
    uint32_t      layers = 1;
};

// Owns the allocator and a transfer path. Uploads copy through one staging
// buffer and wait for the copy, so they are for load time. Stopgap: the
// per frame ring buffers in the plan replace this for dynamic data.
class GpuMemory {
public:
    GpuMemory(VkInstance instance, VkPhysicalDevice physical, VkDevice device,
              VkQueue queue, uint32_t queueFamily);
    ~GpuMemory();
    GpuMemory(const GpuMemory&)            = delete;
    GpuMemory& operator=(const GpuMemory&) = delete;

    Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                        MemoryKind kind);
    void   destroy(Buffer& buffer);

    // Sampled and colour attachment, one mip, in the format the caller names.
    // A cube or cube array view needs a multiple of 6 layers. upload and
    // download move all layers, layer by layer in memory order.
    Image createImage(VkExtent2D extent, VkFormat format, uint32_t layers = 1,
                      VkImageViewType viewType = VK_IMAGE_VIEW_TYPE_2D,
                      ImageUse        use      = ImageUse::Target);
    void  destroy(Image& image);

    // A 2D view of one layer, to draw into it. Destroy it with destroy(view).
    VkImageView createLayerView(const Image& image, uint32_t layer);
    void        destroy(VkImageView& view);

    // Depth attachment, 2D, one mip. It can be sampled and copied from.
    Image createDepthImage(VkExtent2D extent, VkFormat format);

    // The buffer needs VK_BUFFER_USAGE_TRANSFER_DST_BIT.
    void upload(const Buffer& destination, std::span<const std::byte> data);
    // Leaves the image in SHADER_READ_ONLY_OPTIMAL.
    void upload(const Image& destination, std::span<const std::byte> data);

    // The buffer needs VK_BUFFER_USAGE_TRANSFER_SRC_BIT.
    void download(const Buffer& source, std::span<std::byte> out);
    // Expects SHADER_READ_ONLY_OPTIMAL and leaves it there.
    void download(const Image& source, std::span<std::byte> out);

    // Records into a one time command buffer, submits it and waits.
    void submitAndWait(const std::function<void(VkCommandBuffer)>& record);

    // Where a buffer of an array of uniform blocks may start each slice.
    [[nodiscard]] VkDeviceSize uniformAlignment() const {
        return uniformAlignment_;
    }
    // Nanoseconds for one timestamp tick, and how many low bits of a timestamp
    // are valid on the queue. 0 bits means the queue has no timestamps.
    [[nodiscard]] float timestampPeriod() const {
        return timestampPeriod_;
    }
    [[nodiscard]] uint32_t timestampBits() const {
        return timestampBits_;
    }
    [[nodiscard]] VkQueue queue() const {
        return queue_;
    }
    [[nodiscard]] uint32_t queueFamily() const {
        return queueFamily_;
    }

    // Makes host writes to a mapped buffer visible to the GPU. Call it after
    // writing, as the memory may not be coherent.
    void flush(const Buffer& buffer, VkDeviceSize offset, VkDeviceSize size);

    // Allocations the caller made and has not destroyed. Must be 0 before the
    // object is destroyed. The internal staging buffers do not count.
    [[nodiscard]] uint32_t liveAllocations() const;

private:
    void growStaging(VkDeviceSize size);

    VkDevice      device_           = VK_NULL_HANDLE;
    VkQueue       queue_            = VK_NULL_HANDLE;
    uint32_t      queueFamily_      = 0;
    VkDeviceSize  uniformAlignment_ = 1;
    float         timestampPeriod_  = 0.F;
    uint32_t      timestampBits_    = 0;
    VmaAllocator  allocator_        = VK_NULL_HANDLE;
    VkCommandPool pool_             = VK_NULL_HANDLE;
    VkFence       fence_            = VK_NULL_HANDLE;
    Buffer        staging_{};
    Buffer        readback_{};
};

}  // namespace skeleton
