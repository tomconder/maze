#include "render/effect/fxaa.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"
#include "gpu/pass.hpp"
#include "logging/log.hpp"

#include <glm/glm.hpp>
#include <cstdint>

namespace sponge::render {
using gpu::AssetManager;

FXAA::FXAA(const uint32_t width, const uint32_t height) :
    width(width), height(height) {
    const auto shaderCreateInfo = gpu::ShaderCreateInfo{
        .name           = shaderName.data(),
        .vertexShader   = "screenquad.vert",
        .fragmentShader = "fxaa.frag",
    };
    shader = AssetManager::createShader(shaderCreateInfo);

    createTarget();
}

FXAA::~FXAA() = default;

void FXAA::createTarget() {
    // RGB16F, not RGB8. This holds the tone-mapped image on its way into the
    // filter, and an 8-bit target here would quantise it a second time — once
    // undithered on the way in, once dithered on the way out — which is the
    // banding dither8 exists to prevent. Dither belongs at the final write
    // only, which is apply()'s.
    //
    // Linear filtering is required — FXAA samples between texels when blending
    // across detected edges, so nearest-neighbor would negate the entire pass.
    target = gpu::RenderTarget({ .name   = "FXAA",
                                 .width  = width,
                                 .height = height,
                                 .format = gpu::ColorFormat::Rgb16F });
}

void FXAA::begin() const {
    gpu::beginPass({ .target = target.framebuffer() });
}

void FXAA::end() const {
    gpu::endPass();
}

void FXAA::apply(const gpu::Sharpen& sharpen) const {
    // Depth testing would discard full-screen quad fragments behind anything
    // left in the depth buffer from the scene pass — disable for this blit.
    const gpu::StateScope scope(gpu::PipelineState{ .depthTest = false });

    shader->bind();
    shader->setFloat2("rcpFrame", glm::vec2(1.0f / static_cast<float>(width),
                                            1.0f / static_cast<float>(height)));
    sharpen.bind(*shader);

    gpu::bindTexture(0, target.texture());

    quad.draw();

    shader->unbind();
}

void FXAA::resize(const uint32_t newWidth, const uint32_t newHeight) {
    if (width == newWidth && height == newHeight) {
        return;
    }
    width  = newWidth;
    height = newHeight;
    createTarget();
}

}  // namespace sponge::render
