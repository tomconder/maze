#pragma once

#include "gpu/rendertarget.hpp"
#include "gpu/shader.hpp"
#include "gpu/sharpen.hpp"
#include "gpu/texturehandle.hpp"
#include "render/draw/screenquad.hpp"

#include <cstdint>
#include <memory>
#include <string_view>

namespace sponge::gpu {

// Order must match the `tone*` constants in tonemap.slang.
enum class ToneMapper : uint8_t {
    Reinhard = 0,
    Filmic,
    Aces,
    Agx,
    Count,
};

// The linear HDR buffer the scene renders into, and the pass that turns it
// into a display image.
//
// The two belong together: everything upstream of resolve() works in unbounded
// radiance, and resolve() is the single point where the pipeline leaves linear
// space. Bloom extracts from getTexture() before that happens, so its threshold
// is a radiance value rather than a point on an already-compressed curve.
class SceneTarget {
public:
    SceneTarget(uint32_t width, uint32_t height);
    ~SceneTarget();

    SceneTarget(const SceneTarget&)            = delete;
    SceneTarget& operator=(const SceneTarget&) = delete;

    // Draws into the target with the given state. end() puts back the state
    // that begin() replaced.
    void begin(const PipelineState& state) const;
    void end() const;

    // Linear HDR scene colour. Valid after end().
    gpu::TextureHandle getTexture() const {
        return target.texture();
    }

    // Copy the scene color into a texture SSR can sample. The
    // copy is not an attachment of the framebuffer being drawn.
    TextureHandle copyColor() const;

    // Composites bloom in linear light, then tone maps and gamma encodes into
    // whichever framebuffer is currently bound. `bloomTexId` may be 0 when
    // `bloomIntensity` is 0. Set `ditherOutput` only when this pass writes the
    // final 8-bit target — anti-aliasing, when enabled, runs afterwards and
    // dithers on its own write.
    void resolve(gpu::TextureHandle bloomTexId, float bloomIntensity,
                 bool ditherOutput, ToneMapper toneMapper,
                 const Sharpen& sharpen) const;

    void resize(uint32_t newWidth, uint32_t newHeight);

private:
    static constexpr std::string_view shaderName = "tonemap";

    std::shared_ptr<Shader> shader;
    render::ScreenQuad      quad;

    RenderTarget target;
    // A copy of the colour for passes that read what they draw over. A raw
    // texture: it is never drawn into.
    uint32_t colorCopy = 0;

    uint32_t width  = 0;
    uint32_t height = 0;

    void createTarget();
};

}  // namespace sponge::gpu
