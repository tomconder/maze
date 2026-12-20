#pragma once

#include "gpu/pass.hpp"
#include "gpu/texturehandle.hpp"

#include <cstdint>
#include <string>

namespace sponge::gpu {

enum class ColorFormat : uint8_t { R16F, Rgb16F, Rgba16F, Rgba32F };

struct RenderTargetInfo {
    // Labels the framebuffer and its attachments in a GPU debugger.
    std::string name;
    uint32_t    width  = 0;
    uint32_t    height = 0;
    ColorFormat format = ColorFormat::Rgb16F;
    // A depth buffer that only this target's draws use.
    bool depth = false;
};

// One linearly filtered colour texture, and optionally a depth buffer, that a
// pass draws into. Owns them and frees them in the destructor. To resize,
// assign a new target. Targets with several colour attachments or layers are
// still built by hand.
class RenderTarget final {
public:
    RenderTarget() = default;
    explicit RenderTarget(const RenderTargetInfo& info);
    ~RenderTarget();

    RenderTarget(const RenderTarget&)            = delete;
    RenderTarget& operator=(const RenderTarget&) = delete;
    RenderTarget(RenderTarget&& other) noexcept;
    RenderTarget& operator=(RenderTarget&& other) noexcept;

    FramebufferHandle framebuffer() const {
        return { fbo };
    }
    TextureHandle texture() const {
        return { colorTexture };
    }

private:
    void destroy();

    uint32_t fbo          = 0;
    uint32_t colorTexture = 0;
    uint32_t depthRbo     = 0;
};

}  // namespace sponge::gpu
