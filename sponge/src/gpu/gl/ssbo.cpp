#include "gpu/ssbo.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/gl/gl.hpp"

namespace sponge::gpu {

SSBO::SSBO(const std::size_t bytes) {
    glCreateBuffers(1, &id);
    glNamedBufferStorage(id, static_cast<GLsizeiptr>(bytes), nullptr,
                         GL_DYNAMIC_STORAGE_BIT);
}

SSBO::~SSBO() {
    destroyLater(ObjectKind::Buffer, id);
}

void SSBO::update(const void* data, const std::size_t bytes) const {
    glNamedBufferSubData(id, 0, static_cast<GLsizeiptr>(bytes), data);
}

void SSBO::bindBase(const uint32_t binding) const {
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, id);
}

}  // namespace sponge::gpu
