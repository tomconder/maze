#pragma once

#include "gpu/commands.hpp"
#include "gpu/debug/gputimer.hpp"

#include <optional>
#include <string_view>

namespace game::layer::passes {

// Names a pass in the GPU timer, when there is one, and in RenderDoc and
// Nsight captures.
inline void gpuBegin(std::optional<sponge::gpu::debug::GpuTimer>& timer,
                     const std::string_view                       name) {
    sponge::gpu::pushGroup(name);
    if (timer) {
        timer->begin(name);
    }
}

inline void gpuEnd(std::optional<sponge::gpu::debug::GpuTimer>& timer) {
    if (timer) {
        timer->end();
    }
    sponge::gpu::popGroup();
}
}  // namespace game::layer::passes
