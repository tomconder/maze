#include "gpu/vertexbuffer.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/gl/gl.hpp"

namespace sponge::gpu {

VertexBuffer::VertexBuffer(const void* vertices, const std::size_t size) {
    glCreateBuffers(1, &id);
    glNamedBufferStorage(id, static_cast<GLsizeiptr>(size), vertices,
                         GL_DYNAMIC_STORAGE_BIT);
}

VertexBuffer::~VertexBuffer() {
    destroyLater(ObjectKind::Buffer, id);
}

void VertexBuffer::update(const void* vertices, const std::size_t size) const {
    glNamedBufferSubData(id, 0, static_cast<GLsizeiptr>(size), vertices);
}

}  // namespace sponge::gpu
