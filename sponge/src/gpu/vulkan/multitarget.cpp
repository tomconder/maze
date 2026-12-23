#include "gpu/multitarget.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/vulkan/images.hpp"
#include "gpu/vulkan/targets.hpp"
#include "logging/log.hpp"

namespace sponge::gpu {

MultiTarget::MultiTarget(const MultiTargetInfo& info) :
    width(info.width), height(info.height) {
    vulkan::Framebuffer framebuffer;
    for (const auto format : info.colors) {
        colors.push_back(vulkan::createAttachment(
            vulkan::AttachmentKind::Color, vulkan::vkColorFormat(format), width,
            height, vulkan::Filtering::Exact));
        framebuffer.colors.push_back(colors.back());
        formats.color[formats.colorCount++] = format;
    }
    depthTexture = vulkan::createAttachment(
        vulkan::AttachmentKind::Depth, vulkan::vkDepthFormat(DepthFormat::D24),
        width, height);
    framebuffer.depth = depthTexture;
    formats.depth     = DepthFormat::D24;
    fbo               = vulkan::createFramebuffer(framebuffer);
}

MultiTarget::~MultiTarget() {
    destroyLater(ObjectKind::Framebuffer, fbo);
    destroyLater(ObjectKind::Texture, depthTexture);
    destroyLater(ObjectKind::Texture, colors);
}

void MultiTarget::clearColor(const uint32_t              attachment,
                             const std::array<float, 4>& value) const {
    vulkan::clearColorAttachment(fbo, attachment, value);
}

void MultiTarget::blitDepthToBound() const {
    const auto&         s = vulkan::state();
    vulkan::Framebuffer bound;
    if (s.pass.commands == VK_NULL_HANDLE ||
        !vulkan::findFramebuffer(s.pass.framebuffer, bound) ||
        bound.depth == 0) {
        SPONGE_GPU_ERROR("No depth buffer to copy the depth into");
        return;
    }
    vulkan::copyImage(depthTexture, bound.depth);
}

}  // namespace sponge::gpu
