#include "render/effect/ssao.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"
#include "gpu/gl.hpp"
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

    createNoiseTexture();
    createTargets();
}

Ssao::~Ssao() {
    glDeleteTextures(1, &noiseTexture);
}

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

    glCreateTextures(GL_TEXTURE_2D, 1, &noiseTexture);
    glTextureStorage2D(noiseTexture, 1, GL_RG16F, 4, 4);
    glTextureSubImage2D(noiseTexture, 0, 0, 0, 4, 4, GL_RG, GL_FLOAT,
                        noise.data());
    glTextureParameteri(noiseTexture, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTextureParameteri(noiseTexture, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTextureParameteri(noiseTexture, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTextureParameteri(noiseTexture, GL_TEXTURE_WRAP_T, GL_REPEAT);
}

void Ssao::createTargets() {
    const gpu::RenderTargetInfo info{ .name   = "SSAO",
                                      .width  = width,
                                      .height = height,
                                      .format = gpu::ColorFormat::R16F };
    rawTarget  = gpu::RenderTarget(info);
    blurTarget = gpu::RenderTarget(info);
}

void Ssao::process(const gpu::TextureHandle depthTexId,
                   const gpu::TextureHandle normalTexId,
                   const glm::mat4& projection, const glm::mat4& invProjection,
                   const float radius) const {
    const gpu::StateScope scope;
    gpu::setDepthTest(false);
    // The renderer leaves blending on globally, and these targets are
    // single-channel (GL_R16F, no alpha) with undefined shader alpha output:
    // left enabled, every write blended toward the framebuffer's zeroed
    // initial contents instead of landing.
    gpu::setBlend(false);

    gpu::beginPass({ .target = rawTarget.framebuffer(),
                     .width  = width,
                     .height = height });
    ssaoShader->bind();
    ssaoShader->setMat4("projection", projection);
    ssaoShader->setMat4("invProjection", invProjection);
    ssaoShader->setFloat2(
        "noiseScale",
        glm::vec2(static_cast<float>(width), static_cast<float>(height)) / 4.F);
    ssaoShader->setFloat("radius", radius);
    glBindTextureUnit(0, depthTexId.id);
    glBindTextureUnit(1, normalTexId.id);
    glBindTextureUnit(2, noiseTexture);
    quad.draw();
    ssaoShader->unbind();
    gpu::endPass();

    gpu::beginPass({ .target = blurTarget.framebuffer(),
                     .width  = width,
                     .height = height });
    blurShader->bind();
    blurShader->setFloat2(
        "texelSize",
        1.F / glm::vec2(static_cast<float>(width), static_cast<float>(height)));
    glBindTextureUnit(0, rawTarget.texture().id);
    glBindTextureUnit(1, depthTexId.id);
    quad.draw();
    blurShader->unbind();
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
