#pragma once

#include "gpu/debug/gputimer.hpp"
#include "gpu/scenetarget.hpp"
#include "render/effect/bloom.hpp"
#include "render/effect/fxaa.hpp"
#include "render/effect/ssao.hpp"
#include "render/effect/ssr.hpp"
#include "render/effect/taa.hpp"
#include "render/effect/upscale.hpp"
#include "render/visibility/depthprepass.hpp"
#include "thread/mazerenderframe.hpp"

#include <cstdint>
#include <memory>
#include <optional>

namespace game::layer::passes {

// Screen-space ambient occlusion and reflections, bloom, and the resolve to the
// back buffer with FXAA or TAA. Each pass reads a frame snapshot and runs on
// the render thread only.
class Postpass {
public:
    Postpass(uint32_t width, uint32_t height);

    void resize(uint32_t width, uint32_t height);

    // The back buffer size. The scene renders at the size given to the
    // constructor and resize(); the resolve writes to this size.
    void setOutputSize(uint32_t width, uint32_t height);

    // The accumulated TAA history belongs to whatever was on screen before.
    void invalidateTaaHistory();

    // Bound by the lit program.
    sponge::gpu::TextureHandle ssaoTexture() const;

    // Debug capture stages.
    sponge::gpu::TextureHandle fxaaInputTexture() const;
    sponge::gpu::TextureHandle taaInputTexture() const;
    sponge::gpu::TextureHandle taaResolvedTexture() const;

    // Occlusion from the prepass depth and normals. A no-op when SSAO is off.
    void renderSsao(const thread::MazeRenderFrame&               frame,
                    const sponge::render::DepthPrepass&          prepass,
                    std::optional<sponge::gpu::debug::GpuTimer>& timer) const;

    // Reflections over the scene target, when SSR is on and an object uses it.
    void renderSsr(const thread::MazeRenderFrame&               frame,
                   sponge::gpu::SceneTarget&                    target,
                   const sponge::render::DepthPrepass&          prepass,
                   std::optional<sponge::gpu::debug::GpuTimer>& timer) const;

    struct BloomResult {
        sponge::gpu::TextureHandle texture{};
        float                      weight{ 0.F };
    };

    // Extracted from linear radiance, not from the tone-mapped image. The
    // texture is 0 when bloom is off.
    BloomResult
        renderBloom(const thread::MazeRenderFrame&               frame,
                    sponge::gpu::SceneTarget&                    target,
                    std::optional<sponge::gpu::debug::GpuTimer>& timer) const;

    // Tone-maps the scene target to the back buffer, through FXAA or TAA when
    // one is active, or through the upscale pass when the render size is
    // smaller than the output.
    void resolve(const thread::MazeRenderFrame&      frame,
                 sponge::gpu::SceneTarget&           target,
                 const sponge::render::DepthPrepass& prepass,
                 BloomResult bloomResult, bool fxaaActive, bool taaActive,
                 std::optional<sponge::gpu::debug::GpuTimer>& timer) const;

private:
    void setOutputViewport() const;

    uint32_t renderWidth  = 0;
    uint32_t outputWidth  = 0;
    uint32_t outputHeight = 0;

    std::unique_ptr<sponge::render::FXAA>    fxaa;
    std::unique_ptr<sponge::render::TAA>     taa;
    std::unique_ptr<sponge::render::Bloom>   bloom;
    std::unique_ptr<sponge::render::Ssao>    ssao;
    std::unique_ptr<sponge::render::Ssr>     ssr;
    std::unique_ptr<sponge::render::Upscale> upscale;
};
}  // namespace game::layer::passes
