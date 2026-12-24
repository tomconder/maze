#pragma once

#include "shadermodules.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <vector>

namespace skeleton {

struct Pipeline {
    VkPipeline            pipeline  = VK_NULL_HANDLE;
    VkPipelineLayout      layout    = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
};

// The Y rule: an offscreen pass uses the viewport as it is, so row 0 is the
// bottom of the picture. A swapchain pass uses a negative height viewport, so
// row 0 is the top of the window, and flips the front face to match.
enum class RenderTarget {
    Offscreen,
    Swapchain,
};

VkViewport makeViewport(VkExtent2D extent, RenderTarget target);

enum class CullMode {
    None,
    Back,  // Front faces are the ones that are counter clockwise in the
           // picture.
};

enum class DepthMode {
    Off,
    LessAndWrite,   // Depth attachment of format depthFormat.
    LessEqualTest,  // The same attachment, tested and not written.
};

enum class ColorWrite {
    All,
    None,  // The depth test still runs. For occlusion proxies.
};

inline constexpr VkFormat depthFormat = VK_FORMAT_D32_SFLOAT;

enum class BlendMode {
    Off,             // The fragment replaces the destination (shadow moments).
    AlphaOver,       // Source alpha over the destination.
    DualSourceText,  // Per channel coverage from the second fragment output.
                     // Needs the dualSrcBlend device feature.
};

struct PipelineState {
    CullMode   cull       = CullMode::None;
    DepthMode  depth      = DepthMode::Off;
    BlendMode  blend      = BlendMode::AlphaOver;
    ColorWrite colorWrite = ColorWrite::All;
    // Bytes between two vertices. 0 packs the attributes the vertex stage
    // reads. A mesh buffer that holds more attributes than the stage reads
    // (the depth prepass skips the tangent) needs its own stride.
    uint32_t vertexStride = 0;
    // Colour targets after the first, in order. They share the blend mode.
    std::vector<VkFormat> extraColors;
};

// Builds a dynamic rendering pipeline for one colour target from a vertex and
// a fragment stage. Everything comes from reflection: the descriptor set
// layout from both stages' bindings and the vertex input from the vertex
// stage's inputs, as tightly packed float attributes in one buffer. Fixed
// state: triangle list, alpha blending. Cull and depth come from `state`.
// Returns an empty Pipeline and logs on failure.
Pipeline createGraphicsPipeline(VkDevice device, const ShaderModule& vertex,
                                const ShaderModule& fragment,
                                VkFormat colorFormat, RenderTarget target,
                                const PipelineState& state,
                                VkPipelineCache      cache);

void destroyPipeline(VkDevice device, Pipeline& pipeline);

}  // namespace skeleton
