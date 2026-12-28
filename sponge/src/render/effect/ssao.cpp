#include "render/effect/ssao.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"
#include "gpu/pass.hpp"
#include "logging/log.hpp"

#include <array>
#include <cstdint>
#include <random>

namespace sponge::render {
using gpu::AssetManager;

Ssao::Ssao(const uint32_t width, const uint32_t height) :
    width(width), height(height) {
    ssaoShader = AssetManager::createShader(gpu::ShaderCreateInfo{
        .name           = "ssao",
        .vertexShader   = "screenquad.vert",
        .fragmentShader = "ssao.frag",
    });
    blurShader = AssetManager::createShader(gpu::ShaderCreateInfo{
        .name           = "ssao_blur",
        .vertexShader   = "screenquad.vert",
        .fragmentShader = "ssao_blur.frag",
    });

    upsampleShader = AssetManager::createShader(gpu::ShaderCreateInfo{
        .name           = "ssao_upsample",
        .vertexShader   = "screenquad.vert",
        .fragmentShader = "ssao_upsample.frag",
    });

    createNoiseTexture();
    createTargets();
}

Ssao::~Ssao() = default;

void Ssao::createNoiseTexture() {
    // Random rotation vectors around the tangent-space Z axis (z left at 0,
    // as in the reference technique). Fixed seed: deterministic across runs,
    // no need for the noise pattern itself to vary.
    // NOLINTNEXTLINE(bugprone-random-generator-seed) fixed layout
    std::mt19937                   rng(1337U);
    std::uniform_real_distribution dist(-1.F, 1.F);

    std::array<float, 4 * 4 * 2> noise{};
    for (auto& v : noise) {
        v = dist(rng);
    }

    noiseTexture.emplace(4, 4, gpu::ColorFormat::Rg16F, noise.data());
}

void Ssao::createTargets() {
    gpu::RenderTargetInfo info{ .name   = "SSAO",
                                .width  = halfWidth(),
                                .height = halfHeight(),
                                .format = gpu::ColorFormat::R16F };
    rawTarget  = gpu::RenderTarget(info);
    blurTarget = gpu::RenderTarget(info);

    info.width   = width;
    info.height  = height;
    outputTarget = gpu::RenderTarget(info);
}

void Ssao::process(const gpu::TextureHandle depthTexId,
                   const gpu::TextureHandle normalTexId,
                   const glm::mat4& projection, const glm::mat4& invProjection,
                   const float radius) const {
    // Blending is on by default, and these targets are single-channel
    // (R16F, no alpha) with undefined shader alpha output: left enabled,
    // every write blended toward the framebuffer's zeroed initial contents
    // instead of landing.
    const gpu::StateScope scope(
        gpu::PipelineState{ .depthTest = false, .blend = false });

    const auto rcpFull =
        1.F / glm::vec2(static_cast<float>(width), static_cast<float>(height));
    const auto halfSize = glm::vec2(static_cast<float>(halfWidth()),
                                    static_cast<float>(halfHeight()));

    const std::array ssaoReads{ depthTexId, normalTexId,
                                noiseTexture->handle() };
    gpu::beginPass({ .target = rawTarget.framebuffer(),
                     .width  = halfWidth(),
                     .height = halfHeight(),
                     .reads  = ssaoReads });
    ssaoShader->bind();
    ssaoShader->setMat4("projection", projection);
    ssaoShader->setMat4("invProjection", invProjection);
    ssaoShader->setFloat2("noiseScale", halfSize / 4.F);
    ssaoShader->setFloat2("rcpFull", rcpFull);
    ssaoShader->setFloat("radius", radius);
    gpu::bindTexture(0, depthTexId);
    gpu::bindTexture(1, normalTexId);
    gpu::bindTexture(2, noiseTexture->handle());
    quad.draw();
    ssaoShader->unbind();
    gpu::endPass();

    const std::array blurReads{ rawTarget.texture(), depthTexId };
    gpu::beginPass({ .target = blurTarget.framebuffer(),
                     .width  = halfWidth(),
                     .height = halfHeight(),
                     .reads  = blurReads });
    blurShader->bind();
    blurShader->setFloat2("texelSize", 1.F / halfSize);
    blurShader->setFloat2("rcpFull", rcpFull);
    gpu::bindTexture(0, rawTarget.texture());
    gpu::bindTexture(1, depthTexId);
    quad.draw();
    blurShader->unbind();
    gpu::endPass();

    const std::array upsampleReads{ blurTarget.texture(), depthTexId };
    gpu::beginPass({ .target = outputTarget.framebuffer(),
                     .width  = width,
                     .height = height,
                     .reads  = upsampleReads });
    upsampleShader->bind();
    upsampleShader->setFloat2("halfTexelSize", 1.F / halfSize);
    upsampleShader->setFloat2("rcpFull", rcpFull);
    gpu::bindTexture(0, blurTarget.texture());
    gpu::bindTexture(1, depthTexId);
    quad.draw();
    upsampleShader->unbind();
    gpu::endPass();
}

void Ssao::resize(const uint32_t newWidth, const uint32_t newHeight) {
    if (width == newWidth && height == newHeight) {
        return;
    }
    width  = newWidth;
    height = newHeight;
    createTargets();
}

}  // namespace sponge::render
