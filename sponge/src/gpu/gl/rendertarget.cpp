#include "gpu/rendertarget.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/gl/gl.hpp"

#include <utility>

namespace sponge::gpu {

RenderTarget::RenderTarget(const RenderTargetInfo& info) {
    colorTexture = createRenderTarget(info.width, info.height,
                                      internalFormat(info.format), GL_LINEAR);
    if (info.depth) {
        depthRbo = createDepthRenderbuffer(info.width, info.height);
    }
    fbo     = createFramebuffer(info.name, colorTexture, depthRbo);
    formats = makeFormats({ info.format },
                          info.depth ? DepthFormat::D24 : DepthFormat::None);
}

RenderTarget::~RenderTarget() {
    destroy();
}

RenderTarget::RenderTarget(RenderTarget&& other) noexcept :
    fbo(std::exchange(other.fbo, 0)),
    colorTexture(std::exchange(other.colorTexture, 0)),
    depthRbo(std::exchange(other.depthRbo, 0)),
    formats(other.formats) {}

RenderTarget& RenderTarget::operator=(RenderTarget&& other) noexcept {
    if (this != &other) {
        destroy();
        fbo          = std::exchange(other.fbo, 0);
        colorTexture = std::exchange(other.colorTexture, 0);
        depthRbo     = std::exchange(other.depthRbo, 0);
        formats      = other.formats;
    }
    return *this;
}

void RenderTarget::destroy() {
    destroyLater(ObjectKind::Framebuffer, fbo);
    destroyLater(ObjectKind::Texture, colorTexture);
    destroyLater(ObjectKind::Renderbuffer, depthRbo);
    fbo = colorTexture = depthRbo = 0;
}

}  // namespace sponge::gpu
