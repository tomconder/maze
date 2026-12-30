#pragma once

#include <cstdint>
#include <vector>

namespace sponge::gpu {

class IndexBuffer;
class VertexBuffer;

enum class AttributeType : uint8_t {
    Float,
    // Signed normalized 10:10:10:2, read as a float vector in -1 to 1.
    PackedSnorm,
    // Four unsigned normalized bytes, read as a float vector in 0 to 1.
    Unorm8x4
};

struct VertexAttribute {
    uint32_t      location = 0;
    AttributeType type     = AttributeType::Float;
    // Components of a Float attribute. A packed attribute has four.
    int32_t  count  = 0;
    uint32_t offset = 0;

    bool operator==(const VertexAttribute&) const = default;
};

// How the vertices of one buffer are laid out. A backend that builds a
// pipeline reads it from the VertexArray.
struct VertexLayout {
    uint32_t                     stride = 0;
    std::vector<VertexAttribute> attributes;

    bool operator==(const VertexLayout&) const = default;
};

class VertexArray final {
public:
    VertexArray();

    VertexArray(const VertexArray& vertexArray)            = delete;
    VertexArray& operator=(const VertexArray& vertexArray) = delete;

    ~VertexArray();

    // Setup uses one vertex buffer binding point, 0, and float or packed
    // attributes.
    void setVertexBuffer(const VertexBuffer& vertexBuffer,
                         uint32_t            stride) const;
    void setIndexBuffer(const IndexBuffer& indexBuffer) const;
    void addAttribute(uint32_t location, int32_t count, uint32_t offset) const;
    // A signed normalized 10:10:10:2 attribute (packed 2_10_10_10). The
    // shader reads it as a float vector in -1 to 1.
    void addPackedAttribute(uint32_t location, uint32_t offset) const;
    // Four unsigned normalized bytes, read as a float vector in 0 to 1.
    void addColorAttribute(uint32_t location, uint32_t offset) const;

    // What setVertexBuffer, addAttribute and addPackedAttribute set up.
    const VertexLayout& layout() const {
        return vertexLayout;
    }

    void bind() const;
    void unbind() const;

private:
    mutable uint32_t     id = 0;
    mutable VertexLayout vertexLayout;
};

}  // namespace sponge::gpu
