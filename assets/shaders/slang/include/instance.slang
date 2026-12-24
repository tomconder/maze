#pragma once

// instance.slang: the instance index. For GLSL 450 for OpenGL, SV_InstanceID
// becomes gl_InstanceIndex, which only Vulkan GLSL has, so GLSL reads
// gl_InstanceID. Other targets use the SV_InstanceID value: pass it in. Vulkan
// draws these with firstInstance 0, so the two agree.
uint instanceIndex(uint svInstanceId) {
    __target_switch {
        case glsl:
            __intrinsic_asm "uint(gl_InstanceID)";
        default:
            return svInstanceId;
    }
}

uniform float cubeScale;

// Light cubes, one instance each: three float4 per cube (position, previous
// position, colour), each in xyz. Must match Cube::Instance in cube.hpp.
[[vk::binding(8)]] StructuredBuffer<float4> cubeInstances;
