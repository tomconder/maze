#include "gpu/vertexbuffer.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/vulkan/resources.hpp"

namespace sponge::gpu {

VertexBuffer::VertexBuffer(const void* vertices, const std::size_t size) {
    id =
        vulkan::createBuffer(VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertices, size);
}

VertexBuffer::~VertexBuffer() {
    destroyLater(ObjectKind::Buffer, id);
}

void VertexBuffer::update(const void* vertices, const std::size_t size) const {
    vulkan::writeBuffer(id, vertices, size);
}

}  // namespace sponge::gpu
