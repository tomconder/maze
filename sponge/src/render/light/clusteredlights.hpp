// sponge/src/render/light/clusteredlights.hpp
#pragma once

#include "gpu/shader.hpp"
#include "gpu/ssbo.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sponge::render {

// A view of the cluster grid in place of the lit scene. Must match
// CLUSTER_DEBUG_* in clustered.slang.
enum class ClusterDebugView : int {
    Off        = 0,
    Slice      = 1,  // the depth slice of each pixel
    LightCount = 2,  // the lights in the cluster of each pixel
};

class ClusteredLights {
public:
    // Cluster grid — must match TILES_X/Y/Z in clustered.slang.
    // Simplification: fixed 16x9x24 grid (Doom 2016 shape); slices are less
    // cubic at narrow FOV (already reachable via scroll zoom, gamecamera.cpp),
    // which only coarsens culling, never causes artifacts. upgrade: derive
    // tilesX/Y/Z from FOV/aspect if profiling shows over-lit clusters at
    // min FOV (30 deg).
    static constexpr int tilesX      = 16;
    static constexpr int tilesY      = 9;
    static constexpr int tilesZ      = 24;
    static constexpr int maxClusters = tilesX * tilesY * tilesZ;
    // Near bound of the cluster grid; slices below it are wasted on empty
    // space in front of the camera. Slice 0's AABB extends to the camera
    // near plane so closer fragments are still covered.
    static constexpr float clusterNear = 1.F;
    // Max scene light count; frame snapshots and the debug slider use it too.
    static constexpr int maxLights = 128;
    // Must match MAX_LIGHTS_PER_CLUSTER in clustered.slang. Equal to
    // maxLights so per-cluster truncation (visible cluster seams) cannot
    // occur. ~1.7 MB of index storage.
    static constexpr int maxLightsPerCluster = maxLights;

    // One point or spot light. A point light has spotScale 0 and spotOffset
    // 1, which makes its cone factor 1. A spot light has
    // spotScale = 1 / max(0.001, cosInner - cosOuter) and
    // spotOffset = -cosOuter * spotScale, as KHR_lights_punctual gives them.
    struct LightSource {
        glm::vec3 color{ 1.F };
        glm::vec3 position{ 0.F };
        // World units: a light does not reach past its range.
        float range{ 0.F };
        // The way a spot light points.
        glm::vec3 direction{ 0.F, 0.F, -1.F };
        float     spotScale{ 0.F };
        float     spotOffset{ 1.F };
    };

    // The shader finds the slice of a view depth d as
    // log2(d) * sliceScale(far) - sliceBias(far), which is
    // tilesZ * log(d / clusterNear) / log(far / clusterNear).
    static float sliceScale(const float far) {
        return static_cast<float>(tilesZ) / std::log2(far / clusterNear);
    }
    static float sliceBias(const float far) {
        return std::log2(clusterNear) * sliceScale(far);
    }

    ClusteredLights(float near, float far);

    // Rebuilds the grid if the projection changed and dispatches the
    // clustered light-culling compute shader.
    void update(const LightSource* lights, int numLights, const glm::mat4& view,
                const glm::mat4& projection);

    void bindSSBOs() const;

private:
    // std430 layout, 64 bytes — must match PointLightGPU in
    // cluster_assign.slang and pbr.slang
    struct PointLightGPU {
        glm::vec3 color;
        float     pad0;
        glm::vec3 position;
        float     range;
        glm::vec3 direction;
        float     spotScale;
        float     spotOffset;
        float     pad1;
        float     pad2;
        float     pad3;
    };
    static_assert(sizeof(PointLightGPU) == 64);

    // std430-compatible: explicit padding so vec3 → 16-byte slot.
    // Must match ClusterAABB in cluster_assign.slang.
    struct ClusterAABB {
        glm::vec3 minBounds{ 0.F };
        float     padMin{ 0.F };
        glm::vec3 maxBounds{ 0.F };
        float     padMax{ 0.F };
    };
    static_assert(sizeof(ClusterAABB) == 32);

    // std430 layout, 80 bytes — must match ComputeParams in
    // cluster_assign.slang. The view transform is passed as explicit rows
    // (not a mat4): SSBO matrix layout qualifiers on nested structs are
    // driver-inconsistent, and a transposed read silently breaks culling.
    struct ComputeParams {
        glm::vec4          viewRow0{ 0.F };
        glm::vec4          viewRow1{ 0.F };
        glm::vec4          viewRow2{ 0.F };
        float              near{ 0.F };
        float              far{ 0.F };
        int                numLights{ 0 };
        int                numClusters{ 0 };
        std::array<int, 4> pad{};
    };
    static_assert(sizeof(ComputeParams) == 80);

    // Precomputes view-space AABBs for all clusters from the projection matrix.
    // Called once per unique projection (e.g., on FOV/resize change).
    // Z subdivision: sliceNear_k = near * pow(far/near, k/tilesZ).
    // Must match clusterIndex() in clustered.slang.
    void buildClusterAABBs(const glm::mat4& projection);

    float     near;
    float     far;
    glm::mat4 lastProjection{ 0.F };

    std::vector<ClusterAABB> clusterAABBs;

    gpu::SSBO lightBuffer;   // binding 3 — PointLightGPU[]
    gpu::SSBO lightGrid;     // binding 4 — uvec2[] (base, count) per cluster
    gpu::SSBO lightIndices;  // binding 5 — uint[] light index list
    gpu::SSBO clusterAABBsSSBO;   // binding 6 — ClusterAABB[] (compute input)
    gpu::SSBO computeParamsSSBO;  // binding 7 — ComputeParams

    gpu::Shader assignShader;
};

}  // namespace sponge::render
