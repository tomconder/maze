#include "render/effect/ssr.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"
#include "gpu/gl.hpp"

namespace sponge::render {
using gpu::AssetManager;

Ssr::Ssr() {
    shader = AssetManager::createShader(gpu::ShaderCreateInfo{
        .name           = "ssr",
        .vertexShader   = "screenquad.vert",
        .fragmentShader = "ssr.frag",
    });
}

void Ssr::apply(const gpu::TextureHandle colorTexId,
                const gpu::TextureHandle depthTexId,
                const gpu::TextureHandle normalTexId,
                const glm::mat4&         projection,
                const glm::mat4&         invProjection) const {
    // The shader samples the scene depth, so the depth test would only reject
    // the full-screen quad. Blending stays on: the output alpha is the
    // reflection weight.
    gpu::setDepthTest(false);
    gpu::setBlend(true);
    // The output alpha is the reflection weight, so this pass must not depend
    // on whatever blend function an earlier pass left set.
    gpu::setBlendMode(gpu::BlendMode::AlphaOver);

    shader->bind();
    shader->setMat4("projection", projection);
    shader->setMat4("invProjection", invProjection);
    glBindTextureUnit(0, colorTexId.id);
    glBindTextureUnit(1, depthTexId.id);
    glBindTextureUnit(2, normalTexId.id);
    quad.draw();
    shader->unbind();

    gpu::setDepthTest(true);
}

}  // namespace sponge::render
