#include "gpu/scenetarget.hpp"
#include "gpu/commands.hpp"
#include "gpu/pass.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/deletionqueue.hpp"
#include "gpu/vulkan/images.hpp"
#include "gpu/vulkan/targets.hpp"
#include "logging/log.hpp"

#include <array>
#include <cstdint>

namespace sponge::gpu {

SceneTarget::SceneTarget(const uint32_t width, const uint32_t height) :
    width(width), height(height) {
    shader = AssetManager::createShader(ShaderCreateInfo{
        .name           = shaderName.data(),
        .vertexShader   = "screenquad.vert",
        .fragmentShader = "tonemap.frag",
    });

    createTarget();
}

SceneTarget::~SceneTarget() {
    destroyLater(ObjectKind::Texture, colorCopy);
}

void SceneTarget::createTarget() {
    // RGB16F, not RGB8: the whole point of this target is that radiance above
    // 1.0 survives as far as the bloom extract and the tone map.
    destroyLater(ObjectKind::Texture, colorCopy);
    colorCopy = vulkan::createAttachment(
        vulkan::AttachmentKind::Color,
        vulkan::vkColorFormat(ColorFormat::Rgb16F), width, height);

    target = RenderTarget({ .name   = "Scene",
                            .width  = width,
                            .height = height,
                            .format = ColorFormat::Rgb16F,
                            .depth  = true });
}

void SceneTarget::begin(const PipelineState& state) const {
    beginPass({ .target = target.framebuffer(), .state = state });
}

void SceneTarget::end() const {
    endPass();
}

TextureHandle SceneTarget::copyColor() const {
    vulkan::copyImage(target.texture().id, colorCopy);
    return TextureHandle{ colorCopy };
}

void SceneTarget::resolve(const gpu::TextureHandle bloomTexId,
                          const float bloomIntensity, const bool ditherOutput,
                          const ToneMapper toneMapper,
                          const Sharpen&   sharpen) const {
    // Depth testing would discard the full-screen quad behind whatever the
    // scene pass left in the depth buffer.
    const StateScope scope(PipelineState{ .depthTest = false });

    shader->bind();
    shader->setFloat("bloomIntensity", bloomIntensity);
    shader->setBoolean("ditherOutput", ditherOutput);
    shader->setInteger("toneMapper", static_cast<int>(toneMapper));
    sharpen.bind(*shader);

    bindTexture(0, target.texture());
    bindTexture(1, bloomTexId);

    quad.draw();

    shader->unbind();
}

void SceneTarget::resize(const uint32_t newWidth, const uint32_t newHeight) {
    if (width == newWidth && height == newHeight) {
        return;
    }
    width  = newWidth;
    height = newHeight;
    createTarget();
}

}  // namespace sponge::gpu
