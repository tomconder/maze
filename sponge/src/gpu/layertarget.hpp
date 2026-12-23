#pragma once

#include "gpu/format.hpp"
#include "gpu/pass.hpp"
#include "gpu/texturehandle.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace sponge::gpu {

enum class LayerKind : uint8_t {
    // A 2D array. Every layer also gets a 2D view, for a pass that samples
    // one layer as a plain 2D texture.
    Array2D,
    // A cube array. Layer l * 6 + f is face f of cube l. No layer views.
    CubeArray,
};

enum class LayerFilter : uint8_t { Nearest, Linear };

struct LayerTargetInfo {
    std::string name;
    uint32_t    width  = 0;
    uint32_t    height = 0;
    uint32_t    layers = 0;
    ColorFormat format = ColorFormat::Rgba16F;
    LayerKind   kind   = LayerKind::Array2D;
    LayerFilter filter = LayerFilter::Linear;
    // Outside the texture, a lookup reads this colour. Left out, it reads the
    // nearest edge texel.
    std::optional<std::array<float, 4>> border;
};

// A layered colour texture that a pass draws into one layer at a time, with
// one depth buffer for every layer, because only one layer is drawn at a
// time. Owns the texture, its views and the depth buffer and frees them in
// the destructor.
class LayerTarget final {
public:
    explicit LayerTarget(const LayerTargetInfo& info);
    ~LayerTarget();

    LayerTarget(const LayerTarget&)            = delete;
    LayerTarget& operator=(const LayerTarget&) = delete;
    LayerTarget(LayerTarget&&)                 = delete;
    LayerTarget& operator=(LayerTarget&&)      = delete;

    // Points the framebuffer at layer. Logs a critical message when it is not
    // complete.
    FramebufferHandle attach(uint32_t layer) const;

    TextureHandle texture() const {
        return { id };
    }

    // The 2D view of layer. Only for LayerKind::Array2D.
    TextureHandle layerView(const uint32_t layer) const {
        return { views[layer] };
    }

private:
    uint32_t              id       = 0;
    uint32_t              depthRbo = 0;
    uint32_t              fbo      = 0;
    std::vector<uint32_t> views;
    TargetFormats         formats;
};

}  // namespace sponge::gpu
