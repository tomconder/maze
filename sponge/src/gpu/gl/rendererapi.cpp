#include "gpu/rendererapi.hpp"

#include "gpu/commands.hpp"
#include "gpu/gl/errorhandler.hpp"
#include "gpu/gl/gl.hpp"

namespace sponge::gpu {

void RendererAPI::init() const {
    // Release builds have no debug context, and synchronous output can cost
    // the driver its threaded submission.
#ifndef NDEBUG
    glDebugMessageCallback(glLogMessage, nullptr);
    glEnable(GL_DEBUG_OUTPUT);
    glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
    // do not want driver notification spam
    glDebugMessageControl(GL_DONT_CARE, GL_DONT_CARE,
                          GL_DEBUG_SEVERITY_NOTIFICATION, 0, nullptr, GL_FALSE);
#endif

    // Depth runs from 0 at the near plane to 1 at the far plane, as in
    // Vulkan. The origin stays at the bottom left.
    glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);

    glEnable(GL_MULTISAMPLE);

    apply(PipelineState{});
    glDisable(GL_STENCIL_TEST);
}

void RendererAPI::setClearColor(const glm::vec4& color) const {
    glClearColor(color.r, color.g, color.b, color.a);
}

void RendererAPI::clear(const bool clearColour) const {
    glClear((clearColour ? GL_COLOR_BUFFER_BIT : 0) | GL_DEPTH_BUFFER_BIT);
}

}  // namespace sponge::gpu
