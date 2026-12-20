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

void setDepthFunc(const DepthFunc func) {
    glDepthFunc(func == DepthFunc::Less ? GL_LESS : GL_LEQUAL);
}

void setDepthTest(const bool enabled) {
    setEnabled(GL_DEPTH_TEST, enabled);
}

void setDepthWrite(const bool enabled) {
    glDepthMask(enabled ? GL_TRUE : GL_FALSE);
}

void setBlend(const bool enabled) {
    setEnabled(GL_BLEND, enabled);
}

void setBlendMode(const BlendMode mode) {
    if (mode == BlendMode::DualSourceText) {
        glBlendFunc(GL_SRC1_COLOR, GL_ONE_MINUS_SRC1_COLOR);
    } else {
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
}

void setCullFace(const bool enabled) {
    setEnabled(GL_CULL_FACE, enabled);
}

void setFrontFace(const FrontFace frontFace) {
    glFrontFace(frontFace == FrontFace::Clockwise ? GL_CW : GL_CCW);
}

void setColorMask(const bool enabled) {
    const auto value = enabled ? GL_TRUE : GL_FALSE;
    glColorMask(value, value, value, value);
}

void enablePolygonOffset(const float factor, const float units) {
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(factor, units);
}

void disablePolygonOffset() {
    glDisable(GL_POLYGON_OFFSET_FILL);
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
