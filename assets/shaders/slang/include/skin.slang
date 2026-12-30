#pragma once

#include "include/meshinstance.slang"

// skin.slang: the matrix of a skinned vertex. A skinned model has two buffers.
// meshInstances holds the matrix of every joint after the instance matrices,
// the current pose and then the previous one. skinVertices holds a header, then
// one entry for each vertex of the model's vertex buffer, found by vertex
// index:
//   header  x = where the joint matrices start in meshInstances; 0 for a model
//             no joint moves, and an unbound buffer reads as 0 as well.
//   vertex  x = joints 0 and 1, y = joints 2 and 3, 16 bits each, z = the four
//           weights as unsigned normalized bytes, the first in the lowest.
//           A zero z leaves the vertex where its instance matrix puts it.

[[vk::binding(16)]] StructuredBuffer<uint4> skinVertices;

static const float4x4 identityMatrix = float4x4(
    1.0, 0.0, 0.0, 0.0,
    0.0, 1.0, 0.0, 0.0,
    0.0, 0.0, 1.0, 0.0,
    0.0, 0.0, 0.0, 1.0);

// The joint matrices blended by the weights of `vertex`. poseOffset is 0 for
// the current pose, and previousInstanceOffset for the previous one.
float4x4 skinMatrix(uint vertex, uint poseOffset) {
    uint firstJoint = skinVertices[0].x;
    if (firstJoint == 0) {
        return identityMatrix;
    }
    uint4 skin = skinVertices[vertex + 1];
    if (skin.z == 0) {
        return identityMatrix;
    }
    uint4  joints  = uint4(skin.x & 0xFFFF, skin.x >> 16, skin.y & 0xFFFF, skin.y >> 16);
    float4 weights = float4(skin.z & 0xFF, (skin.z >> 8) & 0xFF, (skin.z >> 16) & 0xFF, skin.z >> 24) / 255.0;
    uint   first   = firstJoint + poseOffset;
    return weights.x * meshInstances[first + joints.x] + weights.y * meshInstances[first + joints.y] +
           weights.z * meshInstances[first + joints.z] + weights.w * meshInstances[first + joints.w];
}
