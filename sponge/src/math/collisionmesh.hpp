#pragma once

#include "math/frustum.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace sponge::math {

// A static triangle mesh that a sphere moves through. Triangles are two
// sided. A BVH over the triangles keeps a move cheap on a large mesh.
class CollisionMesh {
public:
    static constexpr uint32_t defaultLeafTriangles = 4;

    // `indices` holds three per triangle. A leaf holds at most `leafTriangles`
    // triangles; a value past the triangle count makes a single leaf, which
    // is a brute force search.
    CollisionMesh(std::span<const glm::vec3> positions,
                  std::span<const uint32_t>  indices,
                  uint32_t leafTriangles = defaultLeafTriangles);

    // Moves a sphere of `radius` from `from` by `delta`. It stops at the first
    // surface it meets and slides along it with the rest of the move. Returns
    // the new center. A sphere that starts inside a surface is pushed out
    // first.
    glm::vec3 moveSphere(const glm::vec3& from, const glm::vec3& delta,
                         float radius) const;

    bool empty() const {
        return triangles.empty();
    }

private:
    struct Triangle {
        glm::vec3 a;
        glm::vec3 b;
        glm::vec3 c;
    };

    struct Node {
        AABB box;
        // A leaf: `first` is its first triangle and `count` is above 0.
        // An inner node: the left child is the next node, `first` is the
        // right child and `count` is 0.
        uint32_t first{ 0 };
        uint32_t count{ 0 };
    };

    uint32_t build(uint32_t first, uint32_t count, uint32_t leafTriangles);
    // Calls `visit` for each triangle of a leaf that overlaps `box`.
    template <typename Visit>
    void query(const AABB& box, Visit&& visit) const;

    glm::vec3 pushOut(glm::vec3 center, float radius) const;

    std::vector<Triangle> triangles;
    std::vector<Node>     nodes;
};

}  // namespace sponge::math
