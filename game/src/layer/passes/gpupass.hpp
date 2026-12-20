#pragma once

#include "gpu/debug/gputimer.hpp"
#include "gpu/rendererapi.hpp"

#include <optional>
#include <string_view>

namespace game::layer::passes {

// Names a pass in the GPU timer, when there is one, and in RenderDoc and
// Nsight captures.
inline void gpuBegin(std::optional<sponge::gpu::debug::GpuTimer>& timer,
                     const std::string_view                       name) {
    sponge::gpu::RendererAPI::pushGroup(name);
    if (timer) {
        timer->begin(name);
    }
}

inline void gpuEnd(std::optional<sponge::gpu::debug::GpuTimer>& timer) {
    if (timer) {
        timer->end();
    }
    sponge::gpu::RendererAPI::popGroup();
}
}  // namespace game::layer::passes
