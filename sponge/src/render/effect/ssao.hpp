#pragma once

#include "gpu/rendertarget.hpp"
#include "gpu/shader.hpp"
#include "gpu/storagetexture.hpp"
#include "gpu/texturehandle.hpp"
#include "render/draw/screenquad.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <optional>

namespace sponge::render {

// Screen-space ambient occlusion: hemisphere-kernel sampling against the
// depth prepass's depth + view-space normal targets, followed by a
// depth-aware blur to remove the per-pixel noise the random kernel rotation
// introduces. See ssao.slang for the technique.
class Ssao {
public:
    Ssao(uint32_t width, uint32_t height);
    ~Ssao();

    Ssao(const Ssao&)            = delete;
    Ssao& operator=(const Ssao&) = delete;

    // depthTexId/normalTexId are the depth prepass's targets; projection and
    // its inverse are the unjittered camera projection, not the jittered one
    // the prepass depth was rasterized with under TAA. The sub-pixel jitter
    // is ignored.
    void process(gpu::TextureHandle depthTexId, gpu::TextureHandle normalTexId,
                 const glm::mat4& projection, const glm::mat4& invProjection,
                 float radius) const;

    gpu::TextureHandle getTexture() const {
        return blurTarget.texture();
    }

    void resize(uint32_t newWidth, uint32_t newHeight);

private:
    std::shared_ptr<gpu::Shader> ssaoShader;
    std::shared_ptr<gpu::Shader> blurShader;
    ScreenQuad                   quad;

    // 4x4 tiling texture of random rotation vectors, breaking up the kernel's
    // sampling pattern so the blur removes noise instead of banding.
    std::optional<gpu::TilingTexture> noiseTexture;

    gpu::RenderTarget rawTarget;
    gpu::RenderTarget blurTarget;

    uint32_t width  = 0;
    uint32_t height = 0;

    void createNoiseTexture();
    void createTargets();
};

}  // namespace sponge::render
