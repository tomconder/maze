#pragma once

// The Vulkan objects behind the opaque ids of gpu::VertexBuffer, IndexBuffer,
// SSBO and VertexArray. Only gpu/vulkan includes this header.

#include "gpu/vulkan/vulkan.hpp"

#include <cstddef>
#include <cstdint>

namespace sponge::gpu::vulkan {

struct Buffer {
    VkBuffer      handle     = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    // The buffer stays mapped, so a write is a memcpy.
    void*        mapped = nullptr;
    VkDeviceSize size   = 0;
};

// Which buffers a VertexArray binds. A pass reads them when it draws.
struct VertexBinding {
    uint32_t vertexBuffer = 0;
    uint32_t indexBuffer  = 0;
};

// Returns an id above 0. Any thread may call these.
// Vertex and index data given here is static: it goes to device memory and the
// call returns when the copy is done. Such a buffer is not mapped and
// writeBuffer refuses it. Make a buffer that changes with no data.
// A buffer the host reads is not written by the host: the GPU writes it and
// readBuffer copies it out.
enum class HostAccess : uint8_t { Write, Read };

uint32_t createBuffer(VkBufferUsageFlags usage, const void* data,
                      std::size_t size, HostAccess access = HostAccess::Write);
// Copies bytes that the GPU wrote. Call it after the fence of the frame that
// wrote them. The buffer must be made with HostAccess::Read.
void readBuffer(uint32_t id, void* out, std::size_t size);
// The data of a buffer that is written after it was made, such as a batch of
// text. The write is copied at once into a copy that belongs to the buffer, and
// the first draw of each frame (and each draw after a write) reads a copy in
// the memory of that frame. Without this a draw that comes before a later
// write would read the later data, because the GPU runs the frame after all
// the writes.
void writeBuffer(uint32_t id, const void* data, std::size_t size);

// The buffer and the offset in it that a draw in this frame reads, and the
// size of the buffer.
bool resolveBuffer(uint32_t id, VkBuffer& handle, VkDeviceSize& offset,
                   VkDeviceSize& size);

// The same, without the size.
bool resolveBuffer(uint32_t id, VkBuffer& handle, VkDeviceSize& offset);

// Starts the dynamic memory of a frame slot again. Call it when the slot opens.
void resetDynamicMemory(uint32_t slot);
bool findBuffer(uint32_t id, Buffer& out);
void destroyBuffer(uint32_t id);

uint32_t createVertexBinding();
void     setVertexBuffer(uint32_t id, uint32_t buffer);
void     setIndexBuffer(uint32_t id, uint32_t buffer);
bool     findVertexBinding(uint32_t id, VertexBinding& out);
void     destroyVertexBinding(uint32_t id);

// Frees every buffer that is left. Call it before the allocator goes.
void destroyAllResources();

}  // namespace sponge::gpu::vulkan
