#pragma once

#include "gpu/rendertarget.hpp"
#include "gpu/shader.hpp"
#include "gpu/sharpen.hpp"
#include "render/draw/screenquad.hpp"

#include <cstdint>
#include <memory>
#include <string_view>

namespace sponge::render {

// Writes the back buffer from a tone-mapped image at render size, sharpened.
class Upscale {
public:
    Upscale(uint32_t width, uint32_t height);
    ~Upscale();

    Upscale(const Upscale&)            = delete;
    Upscale& operator=(const Upscale&) = delete;

    void begin() const;
    void end() const;
    void apply(const gpu::Sharpen& sharpen) const;

    void resize(uint32_t newWidth, uint32_t newHeight);

private:
    static constexpr std::string_view shaderName = "upscale";

    std::shared_ptr<gpu::Shader> shader;
    ScreenQuad                   quad;
    gpu::RenderTarget            target;

    uint32_t width  = 0;
    uint32_t height = 0;

    void createTarget();
};

}  // namespace sponge::render
