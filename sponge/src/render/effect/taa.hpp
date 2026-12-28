#pragma once

#include "gpu/rendertarget.hpp"
#include "gpu/shader.hpp"
#include "gpu/sharpen.hpp"
#include "gpu/texturehandle.hpp"
#include "render/draw/screenquad.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <string_view>

namespace sponge::render {

// Temporal anti-aliasing. The camera jitters by a sub-pixel offset every
// frame (see haltonJitter()); this class accumulates those samples in a
// ping-pong history buffer, reprojecting the previous frame through the
// velocity buffer and clamping it to the current 3x3 colour box.
class TAA {
public:
    TAA(uint32_t width, uint32_t height);
    ~TAA();

    TAA(const TAA&)            = delete;
    TAA& operator=(const TAA&) = delete;

    // Sub-pixel camera offset in NDC for frame `index`, from the Halton(2,3)
    // sequence. This is the only part of TAA that is not GPU.
    static glm::vec2 haltonJitter(uint32_t index, uint32_t width,
                                  uint32_t height, uint32_t phaseCount);

    // Length of the jitter cycle. Each output pixel needs its own sample
    // phase, and a render pixel covers upscaleRatio squared of them, so the
    // cycle grows with the ratio of output size to render size.
    static uint32_t jitterPhaseCount(float upscaleRatio);

    void begin() const;
    void end() const;

    // Resolves the scene into the history buffer and presents it.
    // `jitter` is this frame's camera offset in NDC, as haltonJitter() gave it.
    // `velocityTexId` supplies per-pixel motion wherever `depthTexId` is not
    // at the far plane; elsewhere the two matrices reproject the camera alone.
    void apply(gpu::TextureHandle depthTexId, gpu::TextureHandle velocityTexId,
               const glm::mat4& invViewProj, const glm::mat4& prevViewProj,
               const glm::vec2& jitter, const gpu::Sharpen& sharpen);

    // The scene input size. The history keeps the output size.
    void resize(uint32_t newWidth, uint32_t newHeight);

    // The back buffer size, which the history and the resolve run at.
    void setOutputSize(uint32_t newWidth, uint32_t newHeight);

    // Drops the accumulated history; the next resolve starts from scratch.
    // The tone-mapped image TAA reads, and the latest resolved history. For
    // debug readback only.
    gpu::TextureHandle getInputTexture() const {
        return sceneTarget.texture();
    }
    gpu::TextureHandle getResolvedTexture() const {
        return historyTargets[historyIndex].texture();
    }

    void invalidateHistory() {
        historyValid = false;
    }

private:
    static constexpr std::string_view resolveShaderName = "taa_resolve";
    static constexpr std::string_view presentShaderName = "taa_present";

    // Weight of the current frame in the accumulation. 0.1 is ~10 frames of
    // convergence — enough to resolve the jitter pattern without visible lag.
    static constexpr float currentWeight = 0.1F;

    std::shared_ptr<gpu::Shader> resolveShader;
    std::shared_ptr<gpu::Shader> presentShader;
    ScreenQuad                   quad;

    gpu::RenderTarget sceneTarget;

    // Ping-pong: historyIndex is the slot written this frame.
    std::array<gpu::RenderTarget, 2> historyTargets;
    uint32_t                         historyIndex = 0;

    uint32_t width        = 0;
    uint32_t height       = 0;
    uint32_t outputWidth  = 0;
    uint32_t outputHeight = 0;
    bool     historyValid = false;

    void createSceneTarget();
    void createHistory();
};

}  // namespace sponge::render
