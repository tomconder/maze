#include "gpu/layertarget.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/vulkan/images.hpp"
#include "gpu/vulkan/targets.hpp"

namespace sponge::gpu {

LayerTarget::LayerTarget(const LayerTargetInfo& info) :
    formats(makeFormats({ info.format }, DepthFormat::D24)) {
    const bool cube = info.kind == LayerKind::CubeArray;

    vulkan::SamplerSpec sampler;
    sampler.filter = info.filter == LayerFilter::Linear ? VK_FILTER_LINEAR :
                                                          VK_FILTER_NEAREST;
    if (info.border) {
        sampler.address = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        sampler.border  = *info.border;
    }
    id = vulkan::createLayeredImage({
        .format = vulkan::vkColorFormat(info.format),
        .viewType =
            cube ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_2D_ARRAY,
        .width   = info.width,
        .height  = info.height,
        .layers  = info.layers,
        .sampler = sampler,
    });

    if (!cube) {
        for (uint32_t layer = 0; layer < info.layers; layer++) {
            views.push_back(vulkan::createLayerView(id, 0, layer));
        }
    }

    depthRbo = vulkan::createAttachment(vulkan::AttachmentKind::Depth,
                                        vulkan::vkDepthFormat(DepthFormat::D24),
                                        info.width, info.height);
    fbo      = vulkan::createFramebuffer({ .depth = depthRbo });
}

LayerTarget::~LayerTarget() {
    destroyLater(ObjectKind::Framebuffer, fbo);
    destroyLater(ObjectKind::Texture, depthRbo);
    destroyLater(ObjectKind::Texture, views);
    destroyLater(ObjectKind::Texture, id);
}

FramebufferHandle LayerTarget::attach(const uint32_t layer) const {
    vulkan::retargetFramebuffer(
        fbo, { .colors = { vulkan::createLayerView(id, 0, layer) },
               .depth  = depthRbo });
    return { fbo, formats };
}

}  // namespace sponge::gpu
