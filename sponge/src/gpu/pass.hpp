#pragma once

#include "gpu/format.hpp"
#include "gpu/pipelinestate.hpp"
#include "gpu/texturehandle.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace sponge::gpu {

// A framebuffer as the passes see it, with the formats of its attachments. Id
// 0 is the default framebuffer.
struct FramebufferHandle {
    uint32_t      id = 0;
    TargetFormats formats;
};

// The clear colour of the window, and of passes that show it where nothing is
// drawn.
inline constexpr std::array<float, 4> defaultClearColor{ 0.36F, 0.36F, 0.36F,
                                                         1.0F };

struct PassInfo {
    FramebufferHandle target;
    // The viewport for the pass. Zero leaves it as it is.
    uint32_t width  = 0;
    uint32_t height = 0;
    // Clear values for the whole target, set before the pass draws. The clear
    // ignores the colour and depth write masks.
    std::optional<std::array<float, 4>> clearColor;
    std::optional<float>                clearDepth;
    // The state the pass draws with, every field set. Left out, the pass
    // draws with the state it finds. endPass() puts back the state that
    // beginPass() replaced.
    std::optional<PipelineState> state;
    // The textures the pass samples. A Debug build asserts in beginPass() that
    // none of them is an attachment of the target: sampling a texture while
    // drawing to it is undefined. Only the textures named here are checked,
    // and a texture view counts as a different texture from its parent.
    std::span<const TextureHandle> reads;
};

// Binds the target, sets the viewport and the state if the pass has them, and
// clears. Passes nest. endPass() ends the latest one: it binds the framebuffer
// that was bound before it and puts back the viewport it replaced.
void beginPass(const PassInfo& info);
void endPass();

}  // namespace sponge::gpu
