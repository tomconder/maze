#pragma once

// instance.slang: the light cube instance data. The draws use firstInstance 0,
// so SV_InstanceID is the index into cubeInstances.

uniform float cubeScale;

// Light cubes, one instance each: three float4 per cube (position, previous
// position, colour), each in xyz. Must match Cube::Instance in cube.hpp.
[[vk::binding(8)]] StructuredBuffer<float4> cubeInstances;
