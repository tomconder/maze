// assets/shaders/slang/include/clustered.slang
#pragma once
#include "lighting.slang"

// Cluster grid; must match tilesX/Y/Z in clusteredlights.hpp.
static const int TILES_X = 16;
static const int TILES_Y = 9;
static const int TILES_Z = 24;

// Max lights per cluster; must match maxLightsPerCluster in clusteredlights.hpp.
// Equal to the max scene light count so per-cluster truncation cannot occur.
static const int MAX_LIGHTS_PER_CLUSTER = 128;

// A point light as the light buffer stores it: explicit padding so each
// float3 takes a 16-byte slot, as std430 lays it out.
struct PointLightGPU {
    float3 color;
    float  pad0;
    float3 position;   // world-space
    float  range;      // culling radius, also where the radiance window ends
    float3 direction;  // the way a spot light points
    float  spotScale;  // cone: saturate(cos * scale + offset), squared
    float  spotOffset;
    float  pad1;
    float  pad2;
    float  pad3;
};

// Debug views of the cluster grid; must match ClusterDebugView in
// clusteredlights.hpp.
static const int CLUSTER_DEBUG_OFF         = 0;
static const int CLUSTER_DEBUG_SLICE       = 1;
static const int CLUSTER_DEBUG_LIGHT_COUNT = 2;

// Lights in a cluster at which the light count view reaches red.
static const float CLUSTER_DEBUG_HOT_LIGHTS = 16.0;

// Blue through green and yellow to red, for t in 0 to 1.
float3 heatRamp(float t) {
    t = saturate(t);
    return saturate(float3(4.0 * t - 2.0, 2.0 - abs(4.0 * t - 2.0),
                           2.0 - 4.0 * t));
}

// Returns the 1-D cluster index for the given fragment.
// viewZ: positive view-space depth = dot(worldPos - cameraPos, cameraForward).
// Do not decode gl_FragCoord.z instead; it disagrees with the view-space
// slice AABBs on this pipeline.
// clusterNear: near bound of the cluster grid (not the camera near plane);
// fragments closer than it clamp into slice 0, whose AABB extends to the
// camera near plane.
// sliceScale, sliceBias: the slice is log2(depth) * scale - bias. Computed by
// ClusteredLights::sliceScale() and sliceBias().
// Z subdivision formula must match buildClusterAABBs() in clusteredlights.cpp.
int clusterIndex(float2 fragCoord, float viewZ, float2 screenSize,
                 float clusterNear, float sliceScale, float sliceBias) {
    int   x = clamp(int(fragCoord.x / screenSize.x * TILES_X), 0, TILES_X - 1);
    int   y = clamp(int(fragCoord.y / screenSize.y * TILES_Y), 0, TILES_Y - 1);
    float d = max(viewZ, clusterNear);
    int   z = clamp(int(log2(d) * sliceScale - sliceBias), 0, TILES_Z - 1);
    return x + y * TILES_X + z * TILES_X * TILES_Y;
}
