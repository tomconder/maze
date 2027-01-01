#include "gpu/vulkan/resources.hpp"

#include "debug/profiler.hpp"
#include "gpu/vulkan/images.hpp"
#include "logging/log.hpp"

#include <array>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace sponge::gpu::vulkan {

namespace {

// The tables are used by the render thread and the loading thread. They are
// never destroyed: a static object, such as a font, can free its buffers after
// the static destructors of this file have run.
// The latest data of a buffer, and where the current frame has a copy of it.
struct Dynamic {
    std::vector<uint8_t> shadow;
    bool                 copied      = false;
    uint64_t             copiedFrame = 0;
    VkDeviceSize         offset      = 0;
};

// One host visible buffer per frame slot. A dynamic buffer is copied here.
constexpr VkDeviceSize dynamicBytes     = 8U * 1024U * 1024U;
constexpr VkDeviceSize dynamicAlignment = 256;

struct DynamicRing {
    uint32_t     buffer = 0;
    VkBuffer     handle = VK_NULL_HANDLE;
    void*        mapped = nullptr;
    VkDeviceSize used   = 0;
};

struct Tables {
    std::mutex                                  mutex;
    std::unordered_map<uint32_t, Buffer>        buffers;
    std::unordered_map<uint32_t, VertexBinding> bindings;
    // The buffers that were written after they were made.
    std::unordered_map<uint32_t, Dynamic> dynamics;
    uint32_t                              nextBuffer  = 1;
    uint32_t                              nextBinding = 1;
};

Tables& tables() {
    static Tables& instance = *new Tables;
    return instance;
}

std::array<DynamicRing, framesInFlight> dynamicRings;

constexpr VkBufferUsageFlags geometryUsage =
    VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;

uint32_t addBuffer(const Buffer& buffer) {
    const std::scoped_lock lock(tables().mutex);
    tables().buffers.emplace(tables().nextBuffer, buffer);
    return tables().nextBuffer++;
}

// The GPU reads geometry on every draw. In host memory that read crosses the
// PCIe bus, so the buffer is in device memory and a staging buffer carries the
// data in. The call returns when the copy is done, so the staging buffer can go
// at once. The destination has no mapping: writeBuffer refuses it.
uint32_t createDeviceBuffer(const VkBufferUsageFlags usage, const void* data,
                            const std::size_t size) {
    SPONGE_PROFILE_SECTION("createDeviceBuffer");

    const uint32_t staging =
        createBuffer(VK_BUFFER_USAGE_TRANSFER_SRC_BIT, data, size);
    Buffer source;
    if (!findBuffer(staging, source)) {
        return 0;
    }

    VkBufferCreateInfo info{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    info.size  = size;
    info.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;

    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

    Buffer buffer;
    if (vmaCreateBuffer(state().allocator, &info, &allocation, &buffer.handle,
                        &buffer.allocation, nullptr) != VK_SUCCESS) {
        SPONGE_GPU_ERROR("Device buffer of {} bytes failed", size);
        destroyBuffer(staging);
        return 0;
    }
    buffer.size = size;

    VkMemoryPropertyFlags memoryFlags = 0;
    vmaGetAllocationMemoryProperties(state().allocator, buffer.allocation,
                                     &memoryFlags);
    if ((memoryFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) == 0) {
        SPONGE_GPU_WARN("Vertex or index buffer of {} bytes is in host memory",
                        size);
    }

    submitOnce([&](const VkCommandBuffer commands) {
        const VkBufferCopy region{ 0, 0, size };
        vkCmdCopyBuffer(commands, source.handle, buffer.handle, 1, &region);

        VkBufferMemoryBarrier2 barrier{
            VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2
        };
        barrier.srcStageMask  = VK_PIPELINE_STAGE_2_COPY_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.dstStageMask  = VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT |
                                VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT;
        barrier.dstAccessMask =
            VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer              = buffer.handle;
        barrier.size                = VK_WHOLE_SIZE;

        VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        dependency.bufferMemoryBarrierCount = 1;
        dependency.pBufferMemoryBarriers    = &barrier;
        state().dispatch.cmdPipelineBarrier2KHR(commands, &dependency);
    });
    destroyBuffer(staging);

    return addBuffer(buffer);
}

void release(const Buffer& buffer) {
    vmaDestroyBuffer(state().allocator, buffer.handle, buffer.allocation);
}

}  // namespace

// Geometry that is made with data is static: it lives in device memory and
// the data reaches it through a staging copy. Every other buffer is host
// visible and mapped, and a write goes straight to it. A write to a buffer the
// GPU still reads is a race, so a buffer that changes goes through
// writeBuffer, which keeps one copy per frame in flight.
uint32_t createBuffer(const VkBufferUsageFlags usage, const void* data,
                      const std::size_t size, const HostAccess access) {
    if (data != nullptr && (usage & geometryUsage) != 0) {
        return createDeviceBuffer(usage, data, size);
    }

    VkBufferCreateInfo info{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    info.size  = size;
    info.usage = usage;

    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_AUTO;
    allocation.flags =
        (access == HostAccess::Read ?
             VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT :
             VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT) |
        VMA_ALLOCATION_CREATE_MAPPED_BIT;

    Buffer            buffer;
    VmaAllocationInfo result{};
    if (vmaCreateBuffer(state().allocator, &info, &allocation, &buffer.handle,
                        &buffer.allocation, &result) != VK_SUCCESS) {
        SPONGE_GPU_ERROR("Buffer of {} bytes failed", size);
        return 0;
    }
    buffer.mapped = result.pMappedData;
    buffer.size   = size;

    if (data != nullptr) {
        std::memcpy(buffer.mapped, data, size);
        vmaFlushAllocation(state().allocator, buffer.allocation, 0, size);
    }

    return addBuffer(buffer);
}

void readBuffer(const uint32_t id, void* out, const std::size_t size) {
    Buffer buffer;
    if (!findBuffer(id, buffer) || buffer.mapped == nullptr ||
        size > buffer.size) {
        SPONGE_GPU_ERROR("Read of {} bytes from buffer {} failed", size, id);
        return;
    }
    vmaInvalidateAllocation(state().allocator, buffer.allocation, 0, size);
    std::memcpy(out, buffer.mapped, size);
}

void writeBuffer(const uint32_t id, const void* data, const std::size_t size) {
    const std::scoped_lock lock(tables().mutex);
    const auto             found = tables().buffers.find(id);
    if (found == tables().buffers.end() || size > found->second.size ||
        found->second.mapped == nullptr) {
        SPONGE_GPU_ERROR("Write of {} bytes to buffer {} failed", size, id);
        return;
    }
    const Buffer& buffer  = found->second;
    Dynamic&      dynamic = tables().dynamics[id];
    if (dynamic.shadow.empty()) {
        const auto* first = static_cast<const uint8_t*>(buffer.mapped);
        dynamic.shadow.assign(first, first + buffer.size);
    }
    std::memcpy(dynamic.shadow.data(), data, size);
    dynamic.copied = false;
    state().bindingEpoch++;
}

bool resolveBuffer(const uint32_t id, VkBuffer& handle, VkDeviceSize& offset) {
    VkDeviceSize size = 0;
    return resolveBuffer(id, handle, offset, size);
}

bool resolveBuffer(const uint32_t id, VkBuffer& handle, VkDeviceSize& offset,
                   VkDeviceSize& size) {
    const std::scoped_lock lock(tables().mutex);
    const auto             found = tables().buffers.find(id);
    if (found == tables().buffers.end()) {
        return false;
    }
    handle = found->second.handle;
    offset = 0;
    size   = found->second.size;

    const auto dynamic = tables().dynamics.find(id);
    if (dynamic == tables().dynamics.end()) {
        return true;
    }
    Dynamic& data = dynamic->second;
    auto&    ring = dynamicRings[state().frameNumber % framesInFlight];
    if (data.copied && data.copiedFrame == state().frameNumber) {
        handle = ring.handle;
        offset = data.offset;
        return true;
    }

    const VkDeviceSize start = (ring.used + dynamicAlignment - 1) /
                               dynamicAlignment * dynamicAlignment;
    if (ring.mapped == nullptr || start + data.shadow.size() > dynamicBytes) {
        SPONGE_GPU_ERROR("Out of dynamic buffer memory in a frame");
        return false;
    }
    std::memcpy(static_cast<uint8_t*>(ring.mapped) + start, data.shadow.data(),
                data.shadow.size());
    ring.used        = start + data.shadow.size();
    data.copied      = true;
    data.copiedFrame = state().frameNumber;
    data.offset      = start;
    handle           = ring.handle;
    offset           = start;
    return true;
}

void resetDynamicMemory(const uint32_t slot) {
    if (dynamicRings[slot].buffer == 0) {
        const uint32_t id = createBuffer(VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                             VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                         nullptr, dynamicBytes);
        Buffer         buffer;
        if (findBuffer(id, buffer)) {
            dynamicRings[slot] = { id, buffer.handle, buffer.mapped, 0 };
        }
    }
    const std::scoped_lock lock(tables().mutex);
    dynamicRings[slot].used = 0;
}

bool findBuffer(const uint32_t id, Buffer& out) {
    const std::scoped_lock lock(tables().mutex);
    const auto             found = tables().buffers.find(id);
    if (found == tables().buffers.end()) {
        return false;
    }
    out = found->second;
    return true;
}

void destroyBuffer(const uint32_t id) {
    Buffer buffer;
    {
        const std::scoped_lock lock(tables().mutex);
        const auto             found = tables().buffers.find(id);
        if (found == tables().buffers.end()) {
            return;
        }
        buffer = found->second;
        tables().buffers.erase(found);
        tables().dynamics.erase(id);
        state().bindingEpoch++;
    }
    release(buffer);
}

uint32_t createVertexBinding() {
    const std::scoped_lock lock(tables().mutex);
    tables().bindings.emplace(tables().nextBinding, VertexBinding{});
    return tables().nextBinding++;
}

void setVertexBuffer(const uint32_t id, const uint32_t buffer) {
    const std::scoped_lock lock(tables().mutex);
    tables().bindings[id].vertexBuffer = buffer;
    state().bindingEpoch++;
}

void setIndexBuffer(const uint32_t id, const uint32_t buffer) {
    const std::scoped_lock lock(tables().mutex);
    tables().bindings[id].indexBuffer = buffer;
    state().bindingEpoch++;
}

bool findVertexBinding(const uint32_t id, VertexBinding& out) {
    const std::scoped_lock lock(tables().mutex);
    const auto             found = tables().bindings.find(id);
    if (found == tables().bindings.end()) {
        return false;
    }
    out = found->second;
    return true;
}

void destroyVertexBinding(const uint32_t id) {
    const std::scoped_lock lock(tables().mutex);
    tables().bindings.erase(id);
    state().bindingEpoch++;
}

void destroyAllResources() {
    const std::scoped_lock lock(tables().mutex);
    for (const auto& entry : tables().buffers) {
        release(entry.second);
    }
    tables().buffers.clear();
    tables().dynamics.clear();
    state().bindingEpoch++;
    dynamicRings = {};
    tables().bindings.clear();
}

}  // namespace sponge::gpu::vulkan
