#include "gpu/rendertarget.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/vulkan/images.hpp"

#include <utility>

namespace sponge::gpu {

RenderTarget::RenderTarget(const RenderTargetInfo& info) {
    colorTexture = vulkan::createAttachment(vulkan::AttachmentKind::Color,
                                            vulkan::vkColorFormat(info.format),
                                            info.width, info.height);
    vulkan::Framebuffer framebuffer;
    framebuffer.colors.push_back(colorTexture);
    if (info.depth) {
        depthRbo = vulkan::createAttachment(
            vulkan::AttachmentKind::Depth,
            vulkan::vkDepthFormat(DepthFormat::D24), info.width, info.height);
        framebuffer.depth = depthRbo;
    }
    fbo     = vulkan::createFramebuffer(framebuffer);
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
    destroyLater(ObjectKind::Texture, depthRbo);
    fbo = colorTexture = depthRbo = 0;
}

}  // namespace sponge::gpu
