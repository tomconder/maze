#include "gpu/vertexarray.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/gl/gl.hpp"
#include "gpu/indexbuffer.hpp"
#include "gpu/vertexbuffer.hpp"

namespace sponge::gpu {

namespace {
// A location holds one attribute, as in the VAO: a second call replaces it.
void record(VertexLayout& layout, const VertexAttribute& attribute) {
    for (auto& existing : layout.attributes) {
        if (existing.location == attribute.location) {
            existing = attribute;
            return;
        }
    }
    layout.attributes.push_back(attribute);
}
}  // namespace

VertexArray::VertexArray() {
    glCreateVertexArrays(1, &id);
}

VertexArray::~VertexArray() {
    destroyLater(ObjectKind::VertexArray, id);
}

void VertexArray::setVertexBuffer(const VertexBuffer& vertexBuffer,
                                  const uint32_t      stride) const {
    vertexLayout.stride = stride;
    glVertexArrayVertexBuffer(id, 0, vertexBuffer.getId(), 0,
                              static_cast<GLsizei>(stride));
}

void VertexArray::setIndexBuffer(const IndexBuffer& indexBuffer) const {
    glVertexArrayElementBuffer(id, indexBuffer.getId());
}

void VertexArray::addAttribute(const uint32_t location, const int32_t count,
                               const uint32_t offset) const {
    record(vertexLayout, { location, AttributeType::Float, count, offset });
    glEnableVertexArrayAttrib(id, location);
    glVertexArrayAttribFormat(id, location, count, GL_FLOAT, GL_FALSE, offset);
    glVertexArrayAttribBinding(id, location, 0);
}

void VertexArray::addPackedAttribute(const uint32_t location,
                                     const uint32_t offset) const {
    record(vertexLayout, { location, AttributeType::PackedSnorm, 4, offset });
    glEnableVertexArrayAttrib(id, location);
    glVertexArrayAttribFormat(id, location, 4, GL_INT_2_10_10_10_REV, GL_TRUE,
                              offset);
    glVertexArrayAttribBinding(id, location, 0);
}

void VertexArray::bind() const {
    glBindVertexArray(id);
}

void VertexArray::unbind() const {
    glBindVertexArray(0);
}

}  // namespace sponge::gpu
