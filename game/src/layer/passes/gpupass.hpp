#pragma once

#include "platform/opengl/debug/gputimer.hpp"
#include "platform/opengl/renderer/rendererapi.hpp"

#include <optional>
#include <string_view>

namespace game::layer::passes {

// Names a pass in the GPU timer, when there is one, and in RenderDoc and
// Nsight captures.
inline void
    gpuBegin(std::optional<sponge::platform::opengl::debug::GpuTimer>& timer,
             const std::string_view                                    name) {
    sponge::platform::opengl::renderer::RendererAPI::pushGroup(name);
    if (timer) {
        timer->begin(name);
    }
}

inline void
    gpuEnd(std::optional<sponge::platform::opengl::debug::GpuTimer>& timer) {
    if (timer) {
        timer->end();
    }
    sponge::platform::opengl::renderer::RendererAPI::popGroup();
}
}  // namespace game::layer::passes
