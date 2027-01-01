#pragma once

#include "asset/format/modeldata.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <span>
#include <vector>

namespace sponge::math {

// A range of one mesh's indices, relative to the mesh, and the depth of the
// clusters in it.
struct IndexRange {
    uint32_t firstIndex{ 0 };
    uint32_t indexCount{ 0 };
    uint32_t depth{ 0 };
};

// A slice of an array: its first element and its count.
struct MeshCut {
    uint32_t first{ 0 };
    uint32_t count{ 0 };
};

// The clusters one view draws, for every mesh of every object.
struct ClusterCut {
    std::vector<IndexRange> ranges;
    // [object][mesh]: the slice of ranges that the mesh draws. A count of 0
    // draws the mesh's LOD0.
    std::vector<std::vector<MeshCut>> meshes;
};

// Appends the cut of one mesh to ranges and returns its slice. A cluster is
// in the cut when passes() is true for its self bounds and false for its
// parent bounds. passes must be monotonic over the hierarchy: true for a
// parent means true for its children. Adjacent clusters of one depth merge
// into one range, so a mesh at LOD0 is one range.
//
// clusters must be in order of depth, as the asset tool writes them. The
// walk goes from the coarsest depth to LOD0 and stops after the first depth
// where every parent passes: the self bounds of a cluster are the parent
// bounds of the clusters it refines, so no finer cluster has a parent that
// fails. A mesh far from the eye reads only its coarse clusters. The slice
// holds the coarsest depth first.
template <typename Passes>
MeshCut appendCut(const std::span<const asset::MeshCluster> clusters,
                  const Passes& passes, std::vector<IndexRange>& ranges) {
    const auto first = static_cast<uint32_t>(ranges.size());
    auto       end   = clusters.end();
    while (end != clusters.begin()) {
        const uint32_t depth = std::prev(end)->depth;
        const auto     begin = std::partition_point(
            clusters.begin(), end, [depth](const asset::MeshCluster& cluster) {
                return cluster.depth < depth;
            });
        bool parentFails = false;
        for (auto it = begin; it != end; ++it) {
            const auto& cluster = *it;
            if (passes(cluster.parent)) {
                continue;
            }
            parentFails = true;
            if (!passes(cluster.self)) {
                continue;
            }
            if (ranges.size() > first) {
                auto& last = ranges.back();
                if (last.depth == cluster.depth &&
                    last.firstIndex + last.indexCount == cluster.firstIndex) {
                    last.indexCount += cluster.indexCount;
                    continue;
                }
            }
            ranges.push_back(
                { cluster.firstIndex, cluster.indexCount, cluster.depth });
        }
        if (!parentFails) {
            break;
        }
        end = begin;
    }
    return { first, static_cast<uint32_t>(ranges.size()) - first };
}

// Screen error of a cluster sphere, in pixels: its error over the distance
// to the near side of the sphere, as in meshoptimizer's clusterlod demo
// (boundsError). It is monotonic over the hierarchy, because a parent sphere
// holds its children and its error is at least theirs. pixelsPerUnit is the
// number of pixels one world unit covers at distance 1: the screen height
// times proj[1][1] / 2.
inline float pixelError(const asset::ClusterBounds& bounds,
                        const glm::vec3& eye, const float pixelsPerUnit,
                        const float zNear) {
    const float distance = glm::distance(bounds.center, eye) - bounds.radius;
    return bounds.error / std::max(distance, zNear) * pixelsPerUnit;
}

// True when pixelError(bounds, eye, pixelsPerUnit, zNear) <= maxError, with
// no square root: error * pixelsPerUnit / maxError must not exceed the
// distance to the near side of the sphere, or zNear when that is closer.
inline bool withinPixelError(const asset::ClusterBounds& bounds,
                             const glm::vec3& eye, const float pixelsPerUnit,
                             const float zNear, const float maxError) {
    // A cluster with no coarser version has error FLT_MAX: cap it so the
    // product cannot overflow.
    constexpr float errorCap = 1e18F;
    const float     scaled =
        std::min(bounds.error, errorCap) * pixelsPerUnit / maxError;
    if (scaled <= zNear) {
        return true;
    }
    const glm::vec3 offset = bounds.center - eye;
    const float     reach  = bounds.radius + scaled;
    return glm::dot(offset, offset) >= reach * reach;
}

}  // namespace sponge::math
