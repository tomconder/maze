#include "render/effect/ssr.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"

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
    // The state sets the blend function too, so this pass does not depend on
    // whatever an earlier pass left set.
    const gpu::StateScope scope(gpu::PipelineState{ .depthTest = false });

    shader->bind();
    shader->setMat4("projection", projection);
    shader->setMat4("invProjection", invProjection);
    gpu::bindTexture(0, colorTexId);
    gpu::bindTexture(1, depthTexId);
    gpu::bindTexture(2, normalTexId);
    quad.draw();
    shader->unbind();
}

}  // namespace sponge::render
