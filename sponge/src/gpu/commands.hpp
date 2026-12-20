#pragma once

#include "gpu/pipelinestate.hpp"
#include "gpu/texturehandle.hpp"

#include <cstdint>
#include <string_view>

namespace sponge::gpu {

// Sets every field of the state, whatever the current state is.
void apply(const PipelineState& state);

// The state as the calls below and apply() last set it. Only calls made
// through gpu/ are tracked, and only on the render thread.
PipelineState currentState();

// Puts the state back on leaving the scope. Use it for a pass that turns
// something off and has to leave the state as it found it. With a state, it
// applies that state first.
class StateScope final {
public:
    StateScope() : saved(currentState()) {}
    explicit StateScope(const PipelineState& state) : saved(currentState()) {
        apply(state);
    }
    ~StateScope() {
        apply(saved);
    }
    StateScope(const StateScope&)            = delete;
    StateScope& operator=(const StateScope&) = delete;

private:
    PipelineState saved;
};

void setViewport(int32_t x, int32_t y, int32_t width, int32_t height);

// Clears the colour buffer of the bound framebuffer to the clear colour.
void clearColor();

void setDepth(DepthFunc func, bool write);
void setDepthFunc(DepthFunc func);
void setDepthTest(bool enabled);
void setDepthWrite(bool enabled);

// Plain on and off. setAlphaBlend() also sets the blend function.
void setBlend(bool enabled);

void setBlendMode(BlendMode mode);

void setCullFace(bool enabled);
void setFrontFace(FrontFace frontFace);

// All four colour channels on or off.
void setColorMask(bool enabled);
// The mask of one colour attachment. It is not tracked: currentState() does
// not show it, and setColorMask() sets every attachment again.
void setAttachmentColorMask(uint32_t attachment, bool red, bool green,
                            bool blue, bool alpha);

void enablePolygonOffset(float factor, float units);
void disablePolygonOffset();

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
