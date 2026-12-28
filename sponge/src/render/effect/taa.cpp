#include "render/effect/taa.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"
#include "gpu/pass.hpp"
#include "logging/log.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace {
// Radical inverse in the given base — the Halton building block.
constexpr float halton(uint32_t index, const uint32_t base) {
    float result   = 0.F;
    float fraction = 1.F / static_cast<float>(base);
    while (index > 0) {
        result += static_cast<float>(index % base) * fraction;
        index /= base;
        fraction /= static_cast<float>(base);
    }
    return result;
}

// Base 2 is exact in binary, so these hold without an epsilon.
static_assert(halton(1, 2) == 0.5F);
static_assert(halton(2, 2) == 0.25F);
static_assert(halton(3, 2) == 0.75F);
static_assert(halton(4, 2) == 0.125F);

// Length of the jitter cycle at full scale. 8 samples resolve a 2x2 sub-pixel
// grid well past the point the 0.1 blend factor can distinguish.
constexpr uint32_t baseJitterPhaseCount = 8;
// The cycle stops growing here: the history is about 10 frames deep, so a
// longer cycle only adds noise.
constexpr uint32_t maxJitterPhaseCount = 32;
}  // namespace

namespace sponge::render {
using gpu::AssetManager;

TAA::TAA(const uint32_t width, const uint32_t height) :
    width(width), height(height), outputWidth(width), outputHeight(height) {
    auto makeShader = [](std::string_view name, const char* frag) {
        return AssetManager::createShader(gpu::ShaderCreateInfo{
            .name           = std::string(name),
            .vertexShader   = "screenquad.vert",
            .fragmentShader = frag,
        });
    };

    resolveShader = makeShader(resolveShaderName, "taa_resolve.frag");
    presentShader = makeShader(presentShaderName, "taa_present.frag");

    createSceneTarget();
    createHistory();
}

TAA::~TAA() = default;

uint32_t TAA::jitterPhaseCount(const float upscaleRatio) {
    const auto count = static_cast<uint32_t>(
        std::lround(static_cast<float>(baseJitterPhaseCount) * upscaleRatio *
                    upscaleRatio));
    return std::clamp(count, baseJitterPhaseCount, maxJitterPhaseCount);
}

glm::vec2 TAA::haltonJitter(const uint32_t index, const uint32_t width,
                            const uint32_t height, const uint32_t phaseCount) {
    if (width == 0 || height == 0) {
        return glm::vec2(0.F);
    }
    // Halton starts at index 1; index 0 is the degenerate (0,0) sample.
    const uint32_t i = (index % phaseCount) + 1;
    // [0,1) sample → [-1,1) sub-pixel offset → NDC (2 units across the screen)
    return glm::vec2((halton(i, 2) - 0.5F) * 2.F / static_cast<float>(width),
                     (halton(i, 3) - 0.5F) * 2.F / static_cast<float>(height));
}

void TAA::createSceneTarget() {
    // Receives the tone-mapped image from SceneTarget::resolve(). RGB16F
    // rather than 8-bit so the history accumulates without requantising the
    // input every frame.
    sceneTarget = gpu::RenderTarget({ .name   = "TAA scene",
                                      .width  = width,
                                      .height = height,
                                      .format = gpu::ColorFormat::Rgb16F });
}

void TAA::createHistory() {
    // Float history: with a 0.1 blend factor an 8-bit target quantises every
    // increment below 1/255 to zero and the image never converges.
    for (auto& history : historyTargets) {
        history = gpu::RenderTarget({ .name   = "TAA history",
                                      .width  = outputWidth,
                                      .height = outputHeight,
                                      .format = gpu::ColorFormat::Rgb16F });
    }

    historyValid = false;
}

void TAA::begin() const {
    gpu::beginPass({ .target = sceneTarget.framebuffer() });
}

void TAA::end() const {
    gpu::endPass();
}

void TAA::apply(const gpu::TextureHandle depthTexId,
                const gpu::TextureHandle velocityTexId,
                const glm::mat4& invViewProj, const glm::mat4& prevViewProj,
                const glm::vec2& jitter, const gpu::Sharpen& sharpen) {
    // Depth testing would discard the full-screen quad behind whatever the
    // scene pass left in the depth buffer.
    const gpu::StateScope scope(gpu::PipelineState{ .depthTest = false });

    const uint32_t readIndex = historyIndex;
    historyIndex             = 1U - historyIndex;

    // Pass 1: resolve current + reprojected history into the write slot.
    const std::array resolveReads{ sceneTarget.texture(),
                                   historyTargets[readIndex].texture(),
                                   depthTexId, velocityTexId };
    gpu::beginPass({ .target = historyTargets[historyIndex].framebuffer(),
                     .width  = outputWidth,
                     .height = outputHeight,
                     .reads  = resolveReads });

    resolveShader->bind();
    resolveShader->setFloat2("rcpFrame",
                             glm::vec2(1.F / static_cast<float>(width),
                                       1.F / static_cast<float>(height)));
    resolveShader->setFloat2("rcpHistory",
                             glm::vec2(1.F / static_cast<float>(outputWidth),
                                       1.F / static_cast<float>(outputHeight)));
    resolveShader->setBoolean("upscaling",
                              width != outputWidth || height != outputHeight);
    // NDC spans 2 units across the screen, texture coordinates 1.
    resolveShader->setFloat2("jitterUV", jitter * 0.5F);
    resolveShader->setFloat("historyBlend", historyValid ? currentWeight : 1.F);
    resolveShader->setMat4("invViewProj", invViewProj);
    resolveShader->setMat4("prevViewProj", prevViewProj);

    gpu::bindTexture(0, sceneTarget.texture());
    gpu::bindTexture(1, historyTargets[readIndex].texture());
    gpu::bindTexture(2, depthTexId);
    gpu::bindTexture(4, velocityTexId);

    quad.draw();
    resolveShader->unbind();

    // Pass 2: present the resolved history. A blit would skip the dither the
    // rest of the pipeline applies when writing an 8-bit target.
    gpu::endPass();
    gpu::setViewport(0, 0, static_cast<int32_t>(outputWidth),
                     static_cast<int32_t>(outputHeight));

    presentShader->bind();
    sharpen.bind(*presentShader);
    // Unit 1: the present pass shares historyTex with the resolve pass.
    gpu::bindTexture(1, historyTargets[historyIndex].texture());
    quad.draw();
    presentShader->unbind();

    historyValid = true;
}

void TAA::resize(const uint32_t newWidth, const uint32_t newHeight) {
    if (width == newWidth && height == newHeight) {
        return;
    }
    width  = newWidth;
    height = newHeight;
    createSceneTarget();
    historyValid = false;
}

void TAA::setOutputSize(const uint32_t newWidth, const uint32_t newHeight) {
    if (outputWidth == newWidth && outputHeight == newHeight) {
        return;
    }
    outputWidth  = newWidth;
    outputHeight = newHeight;
    createHistory();
}

}  // namespace sponge::render
