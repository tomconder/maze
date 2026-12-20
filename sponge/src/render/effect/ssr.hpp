#pragma once

#include "gpu/shader.hpp"
#include "gpu/texturehandle.hpp"
#include "render/draw/screenquad.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>

namespace sponge::render {

// Screen-space reflection: marches the reflected view ray against the depth
// prepass and blends the scene color it hits over the lit surface. The
// prepass normal alpha holds each pixel's strength, and 0 skips the pixel.
// See ssr.slang for the technique.
class Ssr {
public:
    Ssr();

    Ssr(const Ssr&)            = delete;
    Ssr& operator=(const Ssr&) = delete;

    // Draws into the bound framebuffer with alpha blending. colorTexId must
    // not be an attachment of that framebuffer. projection is the unjittered
    // camera projection, not the jittered one the prepass depth was
    // rasterized with under TAA; the sub-pixel jitter is ignored.
    void apply(gpu::TextureHandle colorTexId, gpu::TextureHandle depthTexId,
               gpu::TextureHandle normalTexId, const glm::mat4& projection,
               const glm::mat4& invProjection) const;

private:
    std::shared_ptr<gpu::Shader> shader;
    ScreenQuad                   quad;
};

}  // namespace sponge::render
