#include "gpu/multitarget.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/gl/gl.hpp"

#include <array>

namespace sponge::gpu {

MultiTarget::MultiTarget(const MultiTargetInfo& info) :
    width(info.width), height(info.height) {
    depthTexture =
        createRenderTarget(width, height, GL_DEPTH_COMPONENT24, GL_NEAREST);

    glCreateFramebuffers(1, &fbo);
    labelObject(GL_FRAMEBUFFER, fbo, info.name + " FBO");
    glNamedFramebufferTexture(fbo, GL_DEPTH_ATTACHMENT, depthTexture, 0);

    std::array<GLenum, TargetFormats::maxColor> drawBuffers{};
    for (const auto format : info.colors) {
        const auto attachment = static_cast<uint32_t>(colors.size());
        colors.push_back(createRenderTarget(
            width, height, internalFormat(format), GL_NEAREST));
        glNamedFramebufferTexture(fbo, GL_COLOR_ATTACHMENT0 + attachment,
                                  colors.back(), 0);
        drawBuffers[attachment]             = GL_COLOR_ATTACHMENT0 + attachment;
        formats.color[formats.colorCount++] = format;
    }
    formats.depth = DepthFormat::D24;
    glNamedFramebufferDrawBuffers(fbo, static_cast<GLsizei>(colors.size()),
                                  drawBuffers.data());
    glNamedFramebufferReadBuffer(fbo, GL_NONE);
    if (glCheckNamedFramebufferStatus(fbo, GL_FRAMEBUFFER) !=
        GL_FRAMEBUFFER_COMPLETE) {
        SPONGE_GL_CRITICAL("{} framebuffer is not complete!", info.name);
    }
}

MultiTarget::~MultiTarget() {
    destroyLater(ObjectKind::Framebuffer, fbo);
    destroyLater(ObjectKind::Texture, depthTexture);
    destroyLater(ObjectKind::Texture, colors);
}

void MultiTarget::clearColor(const uint32_t              attachment,
                             const std::array<float, 4>& value) const {
    glClearNamedFramebufferfv(fbo, GL_COLOR, static_cast<GLint>(attachment),
                              value.data());
}

void MultiTarget::blitDepthToBound() const {
    GLint drawFbo = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
    const auto w = static_cast<GLint>(width);
    const auto h = static_cast<GLint>(height);
    glBlitNamedFramebuffer(fbo, static_cast<GLuint>(drawFbo), 0, 0, w, h, 0, 0,
                           w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
}

}  // namespace sponge::gpu
