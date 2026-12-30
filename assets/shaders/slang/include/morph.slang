#pragma once

#include "include/meshinstance.slang"

// morph.slang: the morph targets of a vertex. A model whose weights a clip
// animates has two buffers. meshInstances holds one matrix for each set of
// weights after the joint matrices, the current pose and then the previous
// one; the weights are the first column of the matrix. morphVertices holds a
// header, then a block of `stride` entries for each vertex of the model's
// vertex buffer, found by vertex index:
//   header  x = stride, 1 + 2 * the most targets of a mesh; 0 for a model with
//             no morph targets, and an unbound buffer reads as 0 as well.
//           y = where the weight matrices start in meshInstances.
//   block   entry 0, x = 1 + the index of the set of weights, 0 for a vertex
//           no weights move. Then for each target the position offset and the
//           normal offset, xyz each.

[[vk::binding(17)]] StructuredBuffer<float4> morphVertices;

// The weights of the first four targets of the vertex, or 0 and false when no
// weights move it. poseOffset is 0 for the current pose, and
// previousInstanceOffset for the previous one.
bool morphWeights(uint vertex, uint poseOffset, out float4 weights, out uint block) {
    weights     = float4(0.0);
    block       = 0;
    uint stride = (uint)morphVertices[0].x;
    if (stride == 0) {
        return false;
    }
    block     = 1 + vertex * stride;
    uint slot = (uint)morphVertices[block].x;
    if (slot == 0) {
        return false;
    }
    float4x4 m = meshInstances[(uint)morphVertices[0].y + slot - 1 + poseOffset];
    weights    = float4(m[0][0], m[1][0], m[2][0], m[3][0]);
    return true;
}

float3 morphPosition(uint vertex, uint poseOffset, float3 position) {
    float4 weights;
    uint   block;
    if (!morphWeights(vertex, poseOffset, weights, block)) {
        return position;
    }
    uint targets = ((uint)morphVertices[0].x - 1) / 2;
    for (uint k = 0; k < targets; k++) {
        position += weights[k] * morphVertices[block + 1 + 2 * k].xyz;
    }
    return position;
}

float3 morphNormal(uint vertex, uint poseOffset, float3 normal) {
    float4 weights;
    uint   block;
    if (!morphWeights(vertex, poseOffset, weights, block)) {
        return normal;
    }
    uint targets = ((uint)morphVertices[0].x - 1) / 2;
    for (uint k = 0; k < targets; k++) {
        normal += weights[k] * morphVertices[block + 2 + 2 * k].xyz;
    }
    return normalize(normal);
}
