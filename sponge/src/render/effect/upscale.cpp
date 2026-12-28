#include "render/effect/upscale.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"
#include "gpu/pass.hpp"

#include <cstdint>

namespace sponge::render {
using gpu::AssetManager;

Upscale::Upscale(const uint32_t width, const uint32_t height) :
    width(width), height(height) {
    const auto shaderCreateInfo = gpu::ShaderCreateInfo{
        .name           = shaderName.data(),
        .vertexShader   = "screenquad.vert",
        .fragmentShader = "upscale.frag",
    };
    shader = AssetManager::createShader(shaderCreateInfo);

    createTarget();
}

Upscale::~Upscale() = default;

void Upscale::createTarget() {
    // RGB16F so the image is quantised to 8 bits once, at the dithered write.
    target = gpu::RenderTarget({ .name   = "Upscale",
                                 .width  = width,
                                 .height = height,
                                 .format = gpu::ColorFormat::Rgb16F });
}

void Upscale::begin() const {
    gpu::beginPass({ .target = target.framebuffer() });
}

void Upscale::end() const {
    gpu::endPass();
}

void Upscale::apply(const gpu::Sharpen& sharpen) const {
    // Depth testing would discard full-screen quad fragments behind anything
    // left in the depth buffer.
    const gpu::StateScope scope(gpu::PipelineState{ .depthTest = false });

    shader->bind();
    sharpen.bind(*shader);
    gpu::bindTexture(0, target.texture());
    quad.draw();
    shader->unbind();
}

void Upscale::resize(const uint32_t newWidth, const uint32_t newHeight) {
    if (width == newWidth && height == newHeight) {
        return;
    }
    width  = newWidth;
    height = newHeight;
    createTarget();
}

}  // namespace sponge::render
