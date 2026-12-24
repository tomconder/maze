#pragma once

// The pipelines the draw calls need, made from the shader reflection, the
// state, the vertex layout and the formats of the open pass. Only gpu/vulkan
// includes this header.

#include "gpu/commands.hpp"
#include "gpu/vulkan/drawstate.hpp"
#include "gpu/vulkan/shadermodules.hpp"

#include <vector>

namespace sponge::gpu::vulkan {

// A resource of the shader's descriptor set, with the stages that read it.
struct SetBinding {
    uint32_t         binding       = 0;
    VkDescriptorType type          = VK_DESCRIPTOR_TYPE_SAMPLER;
    uint32_t         count         = 1;
    VkImageViewType  imageViewType = VK_IMAGE_VIEW_TYPE_2D;
};

struct DrawPipeline {
    VkPipeline              pipeline = VK_NULL_HANDLE;
    VkPipelineLayout        layout   = VK_NULL_HANDLE;
    std::vector<SetBinding> bindings;
};

// The pipeline for a draw with the state in drawState(), the tracked state
// and the open pass. Returns false and logs if there is none.
bool pipelineFor(Topology topology, DrawPipeline& out);

// The pipeline of the bound compute program. Returns false and logs if there
// is none.
bool computePipelineFor(DrawPipeline& out);

// Frees the pipelines and the layout of a program.
void destroyProgramPipelines(uint32_t program);

void destroyAllPipelines();

}  // namespace sponge::gpu::vulkan
