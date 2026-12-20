#include "gpu/rendererapi.hpp"

#include "gpu/errorhandler.hpp"
#include "gpu/gl.hpp"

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

    glEnable(GL_MULTISAMPLE);

    glDepthFunc(GL_LEQUAL);
    glEnable(GL_DEPTH_TEST);

    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);

    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    glEnable(GL_CULL_FACE);

    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_BLEND);
}

void RendererAPI::setClearColor(const glm::vec4& color) const {
    glClearColor(color.r, color.g, color.b, color.a);
}

void RendererAPI::clear(const bool clearColour) const {
    glClear((clearColour ? GL_COLOR_BUFFER_BIT : 0) | GL_DEPTH_BUFFER_BIT);
}

}  // namespace sponge::gpu
