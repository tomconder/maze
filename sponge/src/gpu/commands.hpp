#pragma once

#include "gpu/pipelinestate.hpp"
#include "gpu/texturehandle.hpp"

#include <cstdint>
#include <string_view>

namespace sponge::gpu {

// Sets every field of the state, whatever the current state is.
void apply(const PipelineState& state);

void setViewport(int32_t x, int32_t y, int32_t width, int32_t height);

// Clears the colour buffer of the bound framebuffer to the clear colour.
void clearColor();

void setDepth(DepthFunc func, bool write);

// On: blend with the global default, source alpha over the destination.
void setAlphaBlend(bool enabled);

// Limits drawing to a pixel rectangle until disableScissor(). The origin is
// the bottom left corner of the framebuffer, as in GL.
void setScissor(int32_t x, int32_t y, int32_t width, int32_t height);
void disableScissor();

void bindTexture(uint32_t unit, TextureHandle texture);

// Hands the queued commands to the GPU now. The driver otherwise holds
// them until the swap, so the GPU starts only after the CPU has recorded
// the whole frame.
void flush();

// Names the GL calls between pushGroup() and popGroup() in a RenderDoc or
// Nsight capture. Calls must pair. The name need not end in a null.
void pushGroup(std::string_view name);
void popGroup();

}  // namespace sponge::gpu
