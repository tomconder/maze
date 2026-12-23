#include "gpu/cubemap.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/vulkan/images.hpp"
#include "gpu/vulkan/targets.hpp"
#include "logging/log.hpp"

namespace sponge::gpu {

CubeMap::CubeMap(const uint32_t size, const uint32_t levels) : size(size) {
    id = vulkan::createLayeredImage({
        .format   = vulkan::vkColorFormat(ColorFormat::Rgba16F),
        .viewType = VK_IMAGE_VIEW_TYPE_CUBE,
        .width    = size,
        .height   = size,
        .levels   = levels,
        .layers   = faceCount,
    });
}

CubeMap::~CubeMap() {
    destroyLater(ObjectKind::Texture, id);
}

void CubeMap::generateMipmaps() const {
    vulkan::generateMipmaps(id);
}

void CubeMap::copyLevel0From(const CubeMap& source) const {
    if (source.size != size) {
        SPONGE_GPU_ERROR("Cube copy from {} to {}", source.size, size);
        return;
    }
    vulkan::copyImage(source.id, id);
}

CubeFaceTarget::CubeFaceTarget(const uint32_t size, const DepthFormat depth) :
    formats(makeFormats({ ColorFormat::Rgba16F }, depth)) {
    if (depth != DepthFormat::None) {
        depthRbo =
            vulkan::createAttachment(vulkan::AttachmentKind::Depth,
                                     vulkan::vkDepthFormat(depth), size, size);
    }
    fbo = vulkan::createFramebuffer({ .depth = depthRbo });
}

CubeFaceTarget::~CubeFaceTarget() {
    destroyLater(ObjectKind::Framebuffer, fbo);
    destroyLater(ObjectKind::Texture, depthRbo);
}

FramebufferHandle CubeFaceTarget::attach(const CubeMap& cube,
                                         const uint32_t level,
                                         const uint32_t face) const {
    vulkan::retargetFramebuffer(
        fbo,
        { .colors = { vulkan::createLayerView(cube.handle().id, level, face) },
          .depth  = depthRbo });
    return { fbo, formats };
}

}  // namespace sponge::gpu
