#pragma once

#include "gpu/format.hpp"
#include "gpu/pass.hpp"
#include "gpu/texturehandle.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace sponge::gpu {

struct MultiTargetInfo {
    // Labels the framebuffer in a GPU debugger.
    std::string              name;
    uint32_t                 width  = 0;
    uint32_t                 height = 0;
    std::vector<ColorFormat> colors;
};

// Several nearest filtered colour textures and a D24 depth texture, in one
// framebuffer, that a pass draws into and later passes sample. Owns them and
// frees them in the destructor. To resize, build a new one.
class MultiTarget final {
public:
    explicit MultiTarget(const MultiTargetInfo& info);
    ~MultiTarget();

    MultiTarget(const MultiTarget&)            = delete;
    MultiTarget& operator=(const MultiTarget&) = delete;
    MultiTarget(MultiTarget&&)                 = delete;
    MultiTarget& operator=(MultiTarget&&)      = delete;

    FramebufferHandle framebuffer() const {
        return { fbo, formats };
    }

    TextureHandle color(const uint32_t attachment) const {
        return { colors[attachment] };
    }

    TextureHandle depth() const {
        return { depthTexture };
    }

    // Sets one colour attachment to a value, whatever the clear colour is.
    void clearColor(uint32_t                    attachment,
                    const std::array<float, 4>& value) const;

    // Copies the depth into the bound draw framebuffer, which must use D24
    // and be the same size.
    void blitDepthToBound() const;

private:
    uint32_t              fbo          = 0;
    uint32_t              depthTexture = 0;
    uint32_t              width        = 0;
    uint32_t              height       = 0;
    std::vector<uint32_t> colors;
    TargetFormats         formats;
};

}  // namespace sponge::gpu
