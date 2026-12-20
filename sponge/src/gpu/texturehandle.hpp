#pragma once

#include <cstdint>

namespace sponge::gpu {

// A GPU texture as game code sees it. Game code passes it around and never
// reads the id. Only the backend does.
struct TextureHandle {
    uint32_t id = 0;

    bool operator==(const TextureHandle&) const = default;
};

}  // namespace sponge::gpu
