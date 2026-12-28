#pragma once

#include "gpu/rendertarget.hpp"
#include "gpu/shader.hpp"
#include "gpu/sharpen.hpp"
#include "gpu/texturehandle.hpp"
#include "render/draw/screenquad.hpp"

#include <cstdint>
#include <memory>
#include <string_view>

namespace sponge::render {

class FXAA {
public:
    FXAA(uint32_t width, uint32_t height);
    ~FXAA();

    FXAA(const FXAA&)            = delete;
    FXAA& operator=(const FXAA&) = delete;

    void begin() const;
    void end() const;
    void apply(const gpu::Sharpen& sharpen) const;

    // The tone-mapped image FXAA reads. For debug readback only.
    gpu::TextureHandle getInputTexture() const {
        return target.texture();
    }

    void resize(uint32_t newWidth, uint32_t newHeight);

private:
    static constexpr std::string_view shaderName = "fxaa";

    std::shared_ptr<gpu::Shader> shader;
    ScreenQuad                   quad;

    // No depth attachment: only the resolve pass's full-screen quad draws
    // here, never scene geometry.
    gpu::RenderTarget target;

    uint32_t width  = 0;
    uint32_t height = 0;

    void createTarget();
};

}  // namespace sponge::render
