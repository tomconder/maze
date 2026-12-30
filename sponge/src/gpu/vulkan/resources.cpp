#include "gpu/vulkan/resources.hpp"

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

void release(const Buffer& buffer) {
    vmaDestroyBuffer(state().allocator, buffer.handle, buffer.allocation);
}

}  // namespace

// Stopgap: every buffer is host visible and mapped, and a write goes straight
// to it. A write to a buffer the GPU still reads is a race. The ceiling: static
// data should live in device memory, behind a staging copy, and a buffer that
// changes each frame needs one copy per frame in flight. The command layer
// that records the copies is the real fix.
uint32_t createBuffer(const VkBufferUsageFlags usage, const void* data,
                      const std::size_t size) {
    VkBufferCreateInfo info{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    info.size  = size;
    info.usage = usage;

    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_AUTO;
    allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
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

    // The GPU reads geometry on every draw. In host memory that read crosses
    // the PCIe bus. AUTO picks the memory by what the GPU offers, so a small
    // BAR window, or none, puts the buffer there without an error.
    constexpr VkBufferUsageFlags geometryUsage =
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if ((usage & geometryUsage) != 0) {
        VkMemoryPropertyFlags memoryFlags = 0;
        vmaGetAllocationMemoryProperties(state().allocator, buffer.allocation,
                                         &memoryFlags);
        if ((memoryFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) == 0) {
            SPONGE_GPU_WARN(
                "Vertex or index buffer of {} bytes is in host memory", size);
        }
    }
    if (data != nullptr) {
        std::memcpy(buffer.mapped, data, size);
    }

    const std::scoped_lock lock(tables().mutex);
    tables().buffers.emplace(tables().nextBuffer, buffer);
    return tables().nextBuffer++;
}

void writeBuffer(const uint32_t id, const void* data, const std::size_t size) {
    const std::scoped_lock lock(tables().mutex);
    const auto             found = tables().buffers.find(id);
    if (found == tables().buffers.end() || size > found->second.size) {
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
}

bool resolveBuffer(const uint32_t id, VkBuffer& handle, VkDeviceSize& offset) {
    const std::scoped_lock lock(tables().mutex);
    const auto             found = tables().buffers.find(id);
    if (found == tables().buffers.end()) {
        return false;
    }
    handle = found->second.handle;
    offset = 0;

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
}

void setIndexBuffer(const uint32_t id, const uint32_t buffer) {
    const std::scoped_lock lock(tables().mutex);
    tables().bindings[id].indexBuffer = buffer;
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
}

void destroyAllResources() {
    const std::scoped_lock lock(tables().mutex);
    for (const auto& entry : tables().buffers) {
        release(entry.second);
    }
    tables().buffers.clear();
    tables().dynamics.clear();
    dynamicRings = {};
    tables().bindings.clear();
}

}  // namespace sponge::gpu::vulkan
