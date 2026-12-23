#pragma once

// The viewport and scissor the calls in gpu/commands.hpp set. A pass reads and
// puts back the viewport. Only gpu/vulkan includes this header.

#include <cstdint>

namespace sponge::gpu::vulkan {

struct Rect {
    int32_t x      = 0;
    int32_t y      = 0;
    int32_t width  = 0;
    int32_t height = 0;
};

Rect currentViewport();

// Records the viewport and scissor into the open pass. A viewport with no
// size covers the whole target.
void recordDynamicState();

}  // namespace sponge::gpu::vulkan
