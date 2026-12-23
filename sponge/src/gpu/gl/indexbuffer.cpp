#include "gpu/indexbuffer.hpp"

#include "gpu/gl/gl.hpp"

namespace sponge::gpu {

IndexBuffer::IndexBuffer(const uint32_t* indices, const std::size_t size) {
    glCreateBuffers(1, &id);
    glNamedBufferStorage(id, static_cast<GLsizeiptr>(size), indices, 0);
}

IndexBuffer::~IndexBuffer() {
    glDeleteBuffers(1, &id);
}

}  // namespace sponge::gpu
