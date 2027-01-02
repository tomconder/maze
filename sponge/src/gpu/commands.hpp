#pragma once

#include "gpu/barrier.hpp"
#include "gpu/format.hpp"
#include "gpu/pipelinestate.hpp"
#include "gpu/texturehandle.hpp"

#include <cstdint>
#include <span>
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

// Clears the colour buffer of the open pass to the clear colour. Does nothing
// with no pass open.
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
// the top left corner of the viewport, as in Vulkan and in the UI.
void setScissor(int32_t x, int32_t y, int32_t width, int32_t height);
void disableScissor();

void bindTexture(uint32_t unit, TextureHandle texture);

enum class Topology : uint8_t { Triangles, TriangleStrip };

// Draws from the bound vertex array.
void drawArrays(Topology topology, uint32_t vertexCount);
void drawArraysInstanced(Topology topology, uint32_t vertexCount,
                         uint32_t instanceCount);

// A run of triangles in the bound 32-bit index buffer. Each index is added
// to baseVertex before it reads a vertex.
struct IndexRange {
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    int32_t  baseVertex = 0;
    // SV_InstanceID counts from firstInstance.
    uint32_t instanceCount = 1;
    uint32_t firstInstance = 0;
};

void drawIndexed(const IndexRange& range);

// One draw for every range. A backend with no multi draw loops.
void multiDrawIndexed(std::span<const IndexRange> ranges);

// Binds level 0 of a texture to an image unit that a shader only writes.
void bindWriteImage(uint32_t unit, TextureHandle texture, ColorFormat format);

void barrier(Barrier kind);

// Hands the queued commands to the GPU now. The driver otherwise holds
// them until the swap, so the GPU starts only after the CPU has recorded
// the whole frame.
void flush();

// Blocks until the GPU has finished every submitted frame. For a capture run
// that needs the answer of a query or a compute pass a frame after it is
// asked for.
void waitIdle();

// The number of the frame that is being recorded.
uint64_t currentFrame();

// True when the GPU has finished every command of a frame that came before the
// current one, so the host can read what those commands wrote. Does not block.
bool frameFinished(uint64_t frame);

// Names the GPU calls between pushGroup() and popGroup() in a RenderDoc or
// Nsight capture. Calls must pair. The name need not end in a null.
void pushGroup(std::string_view name);
void popGroup();

}  // namespace sponge::gpu
