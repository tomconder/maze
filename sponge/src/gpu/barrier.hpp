#pragma once

#include <cstdint>

namespace sponge::gpu {

// What a barrier makes visible to the commands after it. A shader write that
// a later command reads needs one; the barrier names what the read is.
enum class Barrier : uint8_t {
    // Storage buffer writes, read as a storage buffer.
    StorageBuffer,
    // Image writes, read by sampling the texture.
    SampledTexture,
};

}  // namespace sponge::gpu
