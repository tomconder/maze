#pragma once

// meshinstance.slang: the model matrix of each instance of a mesh. A model
// has one buffer. Entry 0 is the identity, for meshes with no instances; the
// others follow in mesh order. The draws set firstInstance. SV_InstanceID
// counts from 0, so the index is SV_StartInstanceLocation + SV_InstanceID.

[[vk::binding(11)]] StructuredBuffer<float4x4> meshInstances;

// The normal under the inverse transpose of the upper 3x3 of m, which is its
// cofactor matrix, up to the determinant. The length is not kept.
float3 instanceNormal(float4x4 m, float3 n) {
    float3 c0 = float3(m[0][0], m[1][0], m[2][0]);
    float3 c1 = float3(m[0][1], m[1][1], m[2][1]);
    float3 c2 = float3(m[0][2], m[1][2], m[2][2]);
    return n.x * cross(c1, c2) + n.y * cross(c2, c0) + n.z * cross(c0, c1);
}
