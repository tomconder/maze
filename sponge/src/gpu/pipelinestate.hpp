#pragma once

#include <cstdint>

namespace sponge::gpu {

enum class DepthFunc : uint8_t { Less, LessEqual };

enum class CullMode : uint8_t { None, Back };

enum class FrontFace : uint8_t { CounterClockwise, Clockwise };

// The fixed function state a draw runs with. The defaults are the state
// RendererAPI::init sets up for the whole run. Blend is source alpha over the
// destination. The scissor rectangle is set apart, by setScissor().
struct PipelineState {
    bool      depthTest   = true;
    DepthFunc depthFunc   = DepthFunc::LessEqual;
    bool      depthWrite  = true;
    bool      blend       = true;
    CullMode  cull        = CullMode::Back;
    FrontFace frontFace   = FrontFace::CounterClockwise;
    bool      scissorTest = false;
};

}  // namespace sponge::gpu
