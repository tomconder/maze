#include "layer/passes/postpass.hpp"

#include "debug/profiler.hpp"
#include "gpu/commands.hpp"
#include "layer/passes/gpupass.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <ranges>

namespace game::layer::passes {
using sponge::gpu::SceneTarget;
using sponge::gpu::debug::GpuTimer;
using sponge::render::Bloom;
using sponge::render::DepthPrepass;
using sponge::render::FXAA;
using sponge::render::Ssao;
using sponge::render::Ssr;
using sponge::render::TAA;
using sponge::render::Upscale;

namespace {
// CAS strength, 0 to 1, when the resolve scales the scene up.
constexpr float upscaleSharpness = 0.5F;
}  // namespace

Postpass::Postpass(const uint32_t width, const uint32_t height) :
    renderWidth(width),
    fxaa(std::make_unique<FXAA>(width, height)),
    taa(std::make_unique<TAA>(width, height)),
    bloom(std::make_unique<Bloom>(width, height)),
    ssao(std::make_unique<Ssao>(width, height)),
    ssr(std::make_unique<Ssr>()),
    upscale(std::make_unique<Upscale>(width, height)) {}

void Postpass::resize(const uint32_t width, const uint32_t height) {
    renderWidth = width;
    fxaa->resize(width, height);
    upscale->resize(width, height);
    taa->resize(width, height);
    bloom->resize(width, height);
    ssao->resize(width, height);
}

void Postpass::setOutputSize(const uint32_t width, const uint32_t height) {
    outputWidth  = width;
    outputHeight = height;
    taa->setOutputSize(width, height);
}

void Postpass::invalidateTaaHistory() {
    taa->invalidateHistory();
}

sponge::gpu::TextureHandle Postpass::ssaoTexture() const {
    return ssao->getTexture();
}

sponge::gpu::TextureHandle Postpass::fxaaInputTexture() const {
    return fxaa->getInputTexture();
}

sponge::gpu::TextureHandle Postpass::taaInputTexture() const {
    return taa->getInputTexture();
}

sponge::gpu::TextureHandle Postpass::taaResolvedTexture() const {
    return taa->getResolvedTexture();
}

void Postpass::renderSsao(const thread::MazeRenderFrame& frame,
                          const DepthPrepass&            prepass,
                          std::optional<GpuTimer>&       timer) const {
    // Skipped when disabled: the lit pass also gates the shader's read of the
    // texture on frame.settings.ssaoEnabled, so a stale/unrun texture is never
    // sampled.
    if (!frame.settings.ssaoEnabled) {
        return;
    }
    SPONGE_PROFILE_SECTION("ssao");
    gpuBegin(timer, "ssao");
    ssao->process(prepass.getDepthTexture(), prepass.getNormalTexture(),
                  frame.cameraProjection, glm::inverse(frame.cameraProjection),
                  frame.settings.ssaoRadius);
    gpuEnd(timer);
}

void Postpass::renderSsr(const thread::MazeRenderFrame& frame,
                         SceneTarget& target, const DepthPrepass& prepass,
                         std::optional<GpuTimer>& timer) const {
    const auto usesSsr = [&frame](const size_t i) {
        return frame.objectReflectivity[i] > 0.F &&
               !(frame.planarActive && i == frame.planarIndex);
    };
    if (frame.settings.ssrEnabled &&
        std::ranges::any_of(
            std::views::iota(size_t{ 0 }, frame.objectReflectivity.size()),
            usesSsr)) {
        SPONGE_PROFILE_SECTION("ssr");
        gpuBegin(timer, "ssr");
        ssr->apply(target.copyColor(), prepass.getDepthTexture(),
                   prepass.getNormalTexture(), frame.cameraProjection,
                   glm::inverse(frame.cameraProjection));
        gpuEnd(timer);
    }
}

Postpass::BloomResult
    Postpass::renderBloom(const thread::MazeRenderFrame& frame,
                          SceneTarget&                   target,
                          std::optional<GpuTimer>&       timer) const {
    if (!frame.settings.bloomEnabled) {
        return {};
    }
    SPONGE_PROFILE_SECTION("bloom");
    gpuBegin(timer, "bloom");
    bloom->process(target.getTexture(), frame.settings.bloomThreshold);
    gpuEnd(timer);
    return { .texture = bloom->getBloomTexture(),
             .weight  = frame.settings.bloomIntensity };
}

void Postpass::setOutputViewport() const {
    sponge::gpu::setViewport(0, 0, static_cast<int32_t>(outputWidth),
                             static_cast<int32_t>(outputHeight));
}

void Postpass::resolve(const thread::MazeRenderFrame& frame,
                       SceneTarget& target, const DepthPrepass& prepass,
                       const BloomResult bloomResult, const bool fxaaActive,
                       const bool               taaActive,
                       std::optional<GpuTimer>& timer) const {
    // Sharpen only what the resolve scales up.
    const auto                 upscaled = renderWidth < outputWidth;
    const sponge::gpu::Sharpen sharpen{
        .strength  = upscaled ? upscaleSharpness : 0.F,
        .rcpOutput = { 1.F / static_cast<float>(outputWidth),
                       1.F / static_cast<float>(outputHeight) },
    };

    // Resolve to display. Anti-aliasing or the upscale, when on, consumes the
    // resolved image and does its own dithered write to the back buffer.
    const auto direct = !fxaaActive && !taaActive && !upscaled;
    {
        SPONGE_PROFILE_SECTION("resolve");
        gpuBegin(timer, "resolve");
        if (fxaaActive) {
            fxaa->begin();
        } else if (taaActive) {
            taa->begin();
        } else if (upscaled) {
            upscale->begin();
        } else {
            setOutputViewport();
        }

        target.resolve(bloomResult.texture, bloomResult.weight, direct,
                       frame.settings.toneMapper);
        gpuEnd(timer);
    }

    if (fxaaActive) {
        SPONGE_PROFILE_SECTION("aa");
        gpuBegin(timer, "aa");
        fxaa->end();
        setOutputViewport();
        fxaa->apply(sharpen);
        gpuEnd(timer);
    } else if (taaActive) {
        // Simplification: TAA accumulates the tone-mapped image, which is where
        // it already ran. Accumulating in linear with a reversible weighting
        // curve resolves highlight edges better, but that change belongs inside
        // TAA, not in this pass order.
        SPONGE_PROFILE_SECTION("aa");
        gpuBegin(timer, "aa");
        taa->end();
        taa->apply(prepass.getDepthTexture(), prepass.getVelocityTexture(),
                   frame.invCameraMVP, frame.prevCameraViewProj, frame.jitter,
                   sharpen);
        gpuEnd(timer);
    } else if (upscaled) {
        SPONGE_PROFILE_SECTION("upscale");
        gpuBegin(timer, "upscale");
        upscale->end();
        setOutputViewport();
        upscale->apply(sharpen);
        gpuEnd(timer);
    }
}
}  // namespace game::layer::passes
