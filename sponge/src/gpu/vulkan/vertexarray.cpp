#include "gpu/vertexarray.hpp"

#include "gpu/indexbuffer.hpp"
#include "gpu/vertexbuffer.hpp"
#include "gpu/vulkan/drawstate.hpp"
#include "gpu/vulkan/resources.hpp"

namespace sponge::gpu {

namespace {
// A location holds one attribute: a second call replaces it.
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
    id = vulkan::createVertexBinding();
}

VertexArray::~VertexArray() {
    vulkan::destroyVertexBinding(id);
}

void VertexArray::setVertexBuffer(const VertexBuffer& vertexBuffer,
                                  const uint32_t      stride) const {
    vertexLayout.stride = stride;
    vulkan::setVertexBuffer(id, vertexBuffer.getId());
}

void VertexArray::setIndexBuffer(const IndexBuffer& indexBuffer) const {
    vulkan::setIndexBuffer(id, indexBuffer.getId());
}

void VertexArray::addAttribute(const uint32_t location, const int32_t count,
                               const uint32_t offset) const {
    record(vertexLayout, { location, AttributeType::Float, count, offset });
}

void VertexArray::addPackedAttribute(const uint32_t location,
                                     const uint32_t offset) const {
    record(vertexLayout, { location, AttributeType::PackedSnorm, 4, offset });
}

void VertexArray::addColorAttribute(const uint32_t location,
                                    const uint32_t offset) const {
    record(vertexLayout, { location, AttributeType::Unorm8x4, 4, offset });
}

// A draw reads the binding.
void VertexArray::bind() const {
    auto& draw       = vulkan::drawState();
    draw.vertexArray = id;
    draw.layout      = vertexLayout;
}

void VertexArray::unbind() const {}

}  // namespace sponge::gpu
