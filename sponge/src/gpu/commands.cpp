#include "gpu/commands.hpp"

#include "debug/profiler.hpp"
#include "gpu/gl.hpp"

namespace sponge::gpu {

namespace {
void setEnabled(const GLenum capability, const bool enabled) {
    if (enabled) {
        glEnable(capability);
    } else {
        glDisable(capability);
    }
}
}  // namespace

void apply(const PipelineState& state) {
    setEnabled(GL_DEPTH_TEST, state.depthTest);
    glDepthFunc(state.depthFunc == DepthFunc::Less ? GL_LESS : GL_LEQUAL);
    glDepthMask(state.depthWrite ? GL_TRUE : GL_FALSE);

    if (state.blend) {
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
    setEnabled(GL_BLEND, state.blend);

    glCullFace(GL_BACK);
    setEnabled(GL_CULL_FACE, state.cull == CullMode::Back);
    glFrontFace(state.frontFace == FrontFace::Clockwise ? GL_CW : GL_CCW);

    setEnabled(GL_SCISSOR_TEST, state.scissorTest);
}

void setViewport(const int32_t x, const int32_t y, const int32_t width,
                 const int32_t height) {
    glViewport(x, y, width, height);
}

void clearColor() {
    glClear(GL_COLOR_BUFFER_BIT);
}

void setDepth(const DepthFunc func, const bool write) {
    glDepthFunc(func == DepthFunc::Less ? GL_LESS : GL_LEQUAL);
    glDepthMask(write ? GL_TRUE : GL_FALSE);
}

void setAlphaBlend(const bool enabled) {
    if (enabled) {
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glEnable(GL_BLEND);
    } else {
        glDisable(GL_BLEND);
    }
}

void setScissor(const int32_t x, const int32_t y, const int32_t width,
                const int32_t height) {
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, y, width, height);
}

void disableScissor() {
    glDisable(GL_SCISSOR_TEST);
}

void bindTexture(const uint32_t unit, const TextureHandle texture) {
    glBindTextureUnit(unit, texture.id);
}

void flush() {
    SPONGE_PROFILE_SECTION("glFlush");
    glFlush();
}

void pushGroup(const std::string_view name) {
    glPushDebugGroup(GL_DEBUG_SOURCE_APPLICATION, 0,
                     static_cast<GLsizei>(name.size()), name.data());
}

void popGroup() {
    glPopDebugGroup();
}

}  // namespace sponge::gpu
