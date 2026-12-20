#pragma once

#include <cstdint>

namespace sponge::gpu {

enum class DepthFunc : uint8_t { Less, LessEqual };

// The blend function. Text uses the dual source mode between beginPass() and
// endPass(). Everything else uses source alpha over the destination.
enum class BlendMode : uint8_t { AlphaOver, DualSourceText };

enum class CullMode : uint8_t { None, Back };

enum class FrontFace : uint8_t { CounterClockwise, Clockwise };

// The fixed function state a draw runs with. The defaults are the state
// RendererAPI::init sets up for the whole run. The scissor rectangle and the
// polygon offset are set apart, by setScissor() and enablePolygonOffset().
struct PipelineState {
    bool      depthTest   = true;
    DepthFunc depthFunc   = DepthFunc::LessEqual;
    bool      depthWrite  = true;
    bool      colorWrite  = true;
    bool      blend       = true;
    BlendMode blendMode   = BlendMode::AlphaOver;
    CullMode  cull        = CullMode::Back;
    FrontFace frontFace   = FrontFace::CounterClockwise;
    bool      scissorTest = false;
};

}  // namespace sponge::gpu
