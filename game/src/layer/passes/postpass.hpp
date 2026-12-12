#pragma once

#include "platform/opengl/debug/gputimer.hpp"
#include "platform/opengl/scene/bloom.hpp"
#include "platform/opengl/scene/depthprepass.hpp"
#include "platform/opengl/scene/fxaa.hpp"
#include "platform/opengl/scene/scenetarget.hpp"
#include "platform/opengl/scene/ssao.hpp"
#include "platform/opengl/scene/ssr.hpp"
#include "platform/opengl/scene/taa.hpp"
#include "thread/mazeframe.hpp"

#include <cstdint>
#include <memory>
#include <optional>

namespace game::layer::passes {

// Screen-space ambient occlusion and reflections, bloom, and the resolve to the
// back buffer with FXAA or TAA. Each pass reads a frame snapshot and runs on
// the render thread only.
class MazePostpass {
public:
    MazePostpass(uint32_t width, uint32_t height);

    void resize(uint32_t width, uint32_t height);

    // The accumulated TAA history belongs to whatever was on screen before.
    void invalidateTaaHistory();

    // Bound by the lit program.
    uint32_t ssaoTexture() const;

    // Debug capture stages.
    uint32_t fxaaInputTexture() const;
    uint32_t taaInputTexture() const;
    uint32_t taaResolvedTexture() const;

    // Occlusion from the prepass depth and normals. A no-op when SSAO is off.
    void renderSsao(
        const thread::MazeRenderFrame&                            frame,
        const sponge::platform::opengl::scene::DepthPrepass&      prepass,
        std::optional<sponge::platform::opengl::debug::GpuTimer>& timer) const;

    // Reflections over the scene target, when SSR is on and an object uses it.
    void renderSsr(
        const thread::MazeRenderFrame&                            frame,
        sponge::platform::opengl::scene::SceneTarget&             target,
        const sponge::platform::opengl::scene::DepthPrepass&      prepass,
        std::optional<sponge::platform::opengl::debug::GpuTimer>& timer) const;

    struct BloomResult {
        uint32_t texture{ 0 };
        float    weight{ 0.F };
    };

    // Extracted from linear radiance, not from the tone-mapped image. The
    // texture is 0 when bloom is off.
    BloomResult renderBloom(
        const thread::MazeRenderFrame&                            frame,
        sponge::platform::opengl::scene::SceneTarget&             target,
        std::optional<sponge::platform::opengl::debug::GpuTimer>& timer) const;

    // Tone-maps the scene target to the back buffer, through FXAA or TAA when
    // one is active.
    void resolve(
        const thread::MazeRenderFrame&                       frame,
        sponge::platform::opengl::scene::SceneTarget&        target,
        const sponge::platform::opengl::scene::DepthPrepass& prepass,
        BloomResult bloomResult, bool fxaaActive, bool taaActive,
        std::optional<sponge::platform::opengl::debug::GpuTimer>& timer) const;

private:
    std::unique_ptr<sponge::platform::opengl::scene::FXAA>  fxaa;
    std::unique_ptr<sponge::platform::opengl::scene::TAA>   taa;
    std::unique_ptr<sponge::platform::opengl::scene::Bloom> bloom;
    std::unique_ptr<sponge::platform::opengl::scene::Ssao>  ssao;
    std::unique_ptr<sponge::platform::opengl::scene::Ssr>   ssr;
};
}  // namespace game::layer::passes
