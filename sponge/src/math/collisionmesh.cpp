#include "math/collisionmesh.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace {
using sponge::math::AABB;

// How far a sphere rests from a surface it stopped at, so the next move does
// not start in contact.
constexpr float contactSkin = 1e-3F;
// Slide again after a hit, up to this many times: a corner needs two.
constexpr int maxSlides        = 4;
constexpr int maxPushOutPasses = 4;
// Below this a triangle has no direction, or a move has no length.
constexpr float  epsilon         = 1e-9F;
constexpr size_t triangleCorners = 3;

struct Hit {
    float     time;
    glm::vec3 normal;
};

AABB boxOf(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
    return { glm::min(a, glm::min(b, c)), glm::max(a, glm::max(b, c)) };
}

AABB merge(const AABB& a, const AABB& b) {
    return { glm::min(a.min, b.min), glm::max(a.max, b.max) };
}

bool overlaps(const AABB& a, const AABB& b) {
    return glm::all(glm::lessThanEqual(a.min, b.max)) &&
           glm::all(glm::lessThanEqual(b.min, a.max));
}

// The closest point of triangle abc to p.
glm::vec3 closestPoint(const glm::vec3& p, const glm::vec3& a,
                       const glm::vec3& b, const glm::vec3& c) {
    const auto  ab = b - a;
    const auto  ac = c - a;
    const auto  ap = p - a;
    const float d1 = glm::dot(ab, ap);
    const float d2 = glm::dot(ac, ap);
    if (d1 <= 0.F && d2 <= 0.F) {
        return a;
    }

    const auto  bp = p - b;
    const float d3 = glm::dot(ab, bp);
    const float d4 = glm::dot(ac, bp);
    if (d3 >= 0.F && d4 <= d3) {
        return b;
    }

    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.F && d1 >= 0.F && d3 <= 0.F) {
        return a + ab * (d1 / (d1 - d3));
    }

    const auto  cp = p - c;
    const float d5 = glm::dot(ab, cp);
    const float d6 = glm::dot(ac, cp);
    if (d6 >= 0.F && d5 <= d6) {
        return c;
    }

    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.F && d2 >= 0.F && d6 <= 0.F) {
        return a + ac * (d2 / (d2 - d6));
    }

    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.F && (d4 - d3) >= 0.F && (d5 - d6) >= 0.F) {
        return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    }

    const float denom = 1.F / (va + vb + vc);
    return a + ab * (vb * denom) + ac * (vc * denom);
}

// The first time in [0, 1] that the moving point `from + t * delta` is
// `radius` from vertex `v`.
std::optional<float> sweepVertex(const glm::vec3& from, const glm::vec3& delta,
                                 const float radius, const glm::vec3& v) {
    const auto  m = from - v;
    const float a = glm::dot(delta, delta);
    const float b = glm::dot(m, delta);
    const float c = glm::dot(m, m) - radius * radius;
    if (c <= 0.F || b >= 0.F) {
        return std::nullopt;
    }
    const float discriminant = b * b - a * c;
    if (discriminant < 0.F) {
        return std::nullopt;
    }
    const float t = (-b - std::sqrt(discriminant)) / a;
    return t <= 1.F ? std::optional(std::max(t, 0.F)) : std::nullopt;
}

// The same for the side of the edge p0 to p1, a cylinder of `radius`. The
// hit must be along the edge: the ends are vertices.
std::optional<float> sweepEdge(const glm::vec3& from, const glm::vec3& delta,
                               const float radius, const glm::vec3& p0,
                               const glm::vec3& p1) {
    const auto  e  = p1 - p0;
    const auto  m  = from - p0;
    const float ee = glm::dot(e, e);
    const float ed = glm::dot(e, delta);
    const float em = glm::dot(e, m);
    const float a  = ee * glm::dot(delta, delta) - ed * ed;
    if (a <= epsilon * ee) {
        return std::nullopt;
    }
    const float b = ee * glm::dot(delta, m) - ed * em;
    const float c = ee * (glm::dot(m, m) - radius * radius) - em * em;
    if (c <= 0.F || b >= 0.F) {
        return std::nullopt;
    }
    const float discriminant = b * b - a * c;
    if (discriminant < 0.F) {
        return std::nullopt;
    }
    const float t = (-b - std::sqrt(discriminant)) / a;
    if (t > 1.F) {
        return std::nullopt;
    }
    const float along = (em + t * ed) / ee;
    if (along < 0.F || along > 1.F) {
        return std::nullopt;
    }
    return std::max(t, 0.F);
}

bool insideTriangle(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b,
                    const glm::vec3& c, const glm::vec3& normal) {
    return glm::dot(glm::cross(b - a, p - a), normal) >= 0.F &&
           glm::dot(glm::cross(c - b, p - b), normal) >= 0.F &&
           glm::dot(glm::cross(a - c, p - c), normal) >= 0.F;
}

// The first contact of a sphere that moves from `from` by `delta` with the
// triangle abc, if it is in [0, 1]. A sphere that already overlaps the
// triangle is not a hit; pushOut() deals with it.
std::optional<Hit> sweepTriangle(const glm::vec3& from, const glm::vec3& delta,
                                 const float radius, const glm::vec3& a,
                                 const glm::vec3& b, const glm::vec3& c) {
    std::optional<Hit> best;
    const auto consider = [&](const float time, const glm::vec3& contact) {
        if (best && time >= best->time) {
            return;
        }
        const auto center = from + delta * time;
        best = Hit{ .time = time, .normal = glm::normalize(center - contact) };
    };

    auto       normal = glm::cross(b - a, c - a);
    const auto length = glm::length(normal);
    if (length <= epsilon) {
        return std::nullopt;
    }
    normal /= length;
    const auto winding = normal;

    // Two sided: face the side the sphere is on.
    float distance = glm::dot(from - a, normal);
    if (distance < 0.F) {
        normal   = -normal;
        distance = -distance;
    }

    const float approach = glm::dot(delta, normal);
    if (approach < 0.F && distance >= radius) {
        const float time = (radius - distance) / approach;
        if (time <= 1.F) {
            const auto contact = from + delta * time - normal * radius;
            if (insideTriangle(contact, a, b, c, winding)) {
                best = Hit{ .time = time, .normal = normal };
            }
        }
    }

    const std::array corners{ a, b, c };
    for (size_t i = 0; i < triangleCorners; i++) {
        const auto& p0 = corners[i];
        const auto& p1 = corners[(i + 1) % triangleCorners];
        if (const auto time = sweepEdge(from, delta, radius, p0, p1)) {
            const auto  e      = p1 - p0;
            const auto  center = from + delta * *time;
            const float along  = glm::dot(center - p0, e) / glm::dot(e, e);
            consider(*time, p0 + e * along);
        }
        if (const auto time = sweepVertex(from, delta, radius, p0)) {
            consider(*time, p0);
        }
    }
    return best;
}
}  // namespace

namespace sponge::math {

CollisionMesh::CollisionMesh(const std::span<const glm::vec3> positions,
                             const std::span<const uint32_t>  indices,
                             const uint32_t                   leafTriangles) {
    const size_t count = indices.size() / triangleCorners;
    triangles.reserve(count);
    for (size_t i = 0; i < count; i++) {
        const auto first = i * triangleCorners;
        triangles.push_back({ positions[indices[first]],
                              positions[indices[first + 1]],
                              positions[indices[first + 2]] });
    }
    if (!triangles.empty()) {
        nodes.reserve(2 * triangles.size() / std::max(leafTriangles, 1U) + 1);
        build(0, static_cast<uint32_t>(triangles.size()), leafTriangles);
    }
}

uint32_t CollisionMesh::build(const uint32_t first, const uint32_t count,
                              const uint32_t leafTriangles) {
    const auto index = static_cast<uint32_t>(nodes.size());
    nodes.emplace_back();

    const auto range       = std::span(triangles).subspan(first, count);
    AABB       box         = boxOf(range[0].a, range[0].b, range[0].c);
    const auto firstCenter = (range[0].a + range[0].b + range[0].c) / 3.F;
    AABB       centroids{ firstCenter, firstCenter };
    for (const auto& t : range) {
        box               = merge(box, boxOf(t.a, t.b, t.c));
        const auto center = (t.a + t.b + t.c) / 3.F;
        centroids.min     = glm::min(centroids.min, center);
        centroids.max     = glm::max(centroids.max, center);
    }
    nodes[index].box = box;

    if (count <= leafTriangles) {
        nodes[index].first = first;
        nodes[index].count = count;
        return index;
    }

    // Split at the median centroid of the longest axis.
    const auto extent = centroids.max - centroids.min;
    const int  axis   = extent.x >= extent.y && extent.x >= extent.z ? 0 :
                        extent.y >= extent.z                         ? 1 :
                                                                       2;
    const auto middle = range.begin() + count / 2;
    std::nth_element(range.begin(), middle, range.end(),
                     [axis](const Triangle& l, const Triangle& r) {
                         return (l.a + l.b + l.c)[axis] <
                                (r.a + r.b + r.c)[axis];
                     });

    build(first, count / 2, leafTriangles);
    const auto right =
        build(first + count / 2, count - count / 2, leafTriangles);
    nodes[index].first = right;
    return index;
}

template <typename Visit>
void CollisionMesh::query(const AABB& box, Visit&& visit) const {
    if (nodes.empty()) {
        return;
    }
    std::vector<uint32_t> stack{ 0 };
    while (!stack.empty()) {
        const auto& node = nodes[stack.back()];
        const auto  self = stack.back();
        stack.pop_back();
        if (!overlaps(node.box, box)) {
            continue;
        }
        if (node.count == 0) {
            stack.push_back(node.first);
            stack.push_back(self + 1);
            continue;
        }
        for (uint32_t i = 0; i < node.count; i++) {
            visit(triangles[node.first + i]);
        }
    }
}

glm::vec3 CollisionMesh::pushOut(glm::vec3 center, const float radius) const {
    for (int pass = 0; pass < maxPushOutPasses; pass++) {
        bool moved = false;
        query({ center - radius, center + radius }, [&](const Triangle& t) {
            const auto  closest  = closestPoint(center, t.a, t.b, t.c);
            const auto  offset   = center - closest;
            const float distance = glm::length(offset);
            if (distance >= radius) {
                return;
            }
            // On the surface itself the offset has no direction: use the
            // face normal.
            const auto direction =
                distance > epsilon ?
                    offset / distance :
                    glm::normalize(glm::cross(t.b - t.a, t.c - t.a));
            center += direction * (radius - distance + contactSkin);
            moved = true;
        });
        if (!moved) {
            break;
        }
    }
    return center;
}

glm::vec3 CollisionMesh::moveSphere(const glm::vec3& from,
                                    const glm::vec3& delta,
                                    const float      radius) const {
    auto center    = pushOut(from, radius);
    auto remaining = delta;

    for (int slide = 0; slide < maxSlides; slide++) {
        if (glm::dot(remaining, remaining) <= epsilon) {
            break;
        }

        const auto         end = center + remaining;
        std::optional<Hit> first;
        query(
            { glm::min(center, end) - radius, glm::max(center, end) + radius },
            [&](const Triangle& t) {
                const auto hit =
                    sweepTriangle(center, remaining, radius, t.a, t.b, t.c);
                if (hit && (!first || hit->time < first->time)) {
                    first = hit;
                }
            });
        if (!first) {
            return center + remaining;
        }

        center += remaining * first->time + first->normal * contactSkin;
        remaining *= 1.F - first->time;
        remaining -=
            first->normal * std::min(glm::dot(remaining, first->normal), 0.F);
    }
    return center;
}

}  // namespace sponge::math
