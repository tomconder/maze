#include "gpu/indexbuffer.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/vulkan/resources.hpp"

namespace sponge::gpu {

IndexBuffer::IndexBuffer(const uint32_t* indices, const std::size_t size) {
    id = vulkan::createBuffer(VK_BUFFER_USAGE_INDEX_BUFFER_BIT, indices, size);
}

IndexBuffer::~IndexBuffer() {
    destroyLater(ObjectKind::Buffer, id);
}

}  // namespace sponge::gpu
