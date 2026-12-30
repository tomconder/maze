#pragma once

#include <glm/glm.hpp>

#include <cstdint>

namespace sponge::asset {
// What a baked model stores and what the GPU reads: 32 bytes, not 52.
// normal and tangent are signed normalized 10:10:10:2 integers
// (packed 2_10_10_10). The GPU turns them back into floats on fetch,
// so the shaders still read float3 / float4. Positions and UVs stay float:
// Sponza's UVs reach 32, where a half float is off by 1/64 of a tile.
// color is glTF COLOR_0 as four unsigned normalized bytes, red lowest.
struct PackedVertex {
    glm::vec3 position;
    glm::vec2 texCoords;
    uint32_t  normal;   // xyz; w unused
    uint32_t  tangent;  // xyz; w = bitangent sign, -1 or 1
    uint32_t  color;    // linear RGBA; 0xFFFFFFFF leaves the albedo alone
};
}  // namespace sponge::asset
