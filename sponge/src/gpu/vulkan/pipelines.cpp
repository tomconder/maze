#include "gpu/vulkan/pipelines.hpp"

#include "gpu/vulkan/programs.hpp"
#include "logging/log.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <mutex>

namespace sponge::gpu::vulkan {

namespace {

constexpr std::array<VkDynamicState, 3> dynamicStates{
    VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
    VK_DYNAMIC_STATE_DEPTH_BIAS
};

struct ProgramLayout {
    VkDescriptorSetLayout   setLayout = VK_NULL_HANDLE;
    VkPipelineLayout        layout    = VK_NULL_HANDLE;
    std::vector<SetBinding> bindings;
};

struct Tables {
    std::mutex                                  mutex;
    std::map<uint32_t, ProgramLayout>           layouts;
    std::map<std::vector<uint32_t>, VkPipeline> pipelines;
    VkPipelineCache                             cache = VK_NULL_HANDLE;
    // The pipeline of the last draw and the key it was made for. A draw
    // with the same key reuses it, with no lookup. Kept in step with
    // pipelines: destroying any of them empties it.
    std::vector<uint32_t> scratchKey;
    std::vector<uint32_t> lastKey;
    DrawPipeline          last;
    bool                  lastValid = false;
};

// Never destroyed, like the other tables. destroyAllPipelines() frees the
// objects.
Tables& tables() {
    static Tables& instance = *new Tables;
    return instance;
}

// A binding that two stages read is one binding.
ProgramLayout makeLayout(const Program& program) {
    std::map<uint32_t, VkDescriptorSetLayoutBinding> merged;
    ProgramLayout                                    result;
    for (const Stage* stage : program.stages) {
        for (const StageBinding& binding : stage->bindings) {
            VkDescriptorSetLayoutBinding& entry = merged[binding.binding];
            if (entry.stageFlags == 0) {
                result.bindings.push_back({ binding.binding, binding.type,
                                            binding.count,
                                            binding.imageViewType });
            }
            entry.binding         = binding.binding;
            entry.descriptorType  = binding.type;
            entry.descriptorCount = binding.count;
            entry.stageFlags |= stage->stage;
        }
    }
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (const auto& entry : merged) {
        bindings.push_back(entry.second);
    }

    auto&                           s = state();
    VkDescriptorSetLayoutCreateInfo info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO
    };
    // The resources are pushed with the draw: no pool, no set to track.
    info.flags        = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    info.bindingCount = static_cast<uint32_t>(bindings.size());
    info.pBindings    = bindings.data();
    vkCreateDescriptorSetLayout(s.device.device, &info, nullptr,
                                &result.setLayout);

    VkPipelineLayoutCreateInfo layoutInfo{
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO
    };
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts    = &result.setLayout;
    vkCreatePipelineLayout(s.device.device, &layoutInfo, nullptr,
                           &result.layout);
    return result;
}

ProgramLayout& layoutOf(const uint32_t id, const Program& program) {
    auto& table = tables();
    auto  found = table.layouts.find(id);
    if (found == table.layouts.end()) {
        found = table.layouts.emplace(id, makeLayout(program)).first;
    }
    return found->second;
}

VkFormat attributeFormat(const VertexAttribute& attribute) {
    if (attribute.type == AttributeType::PackedSnorm) {
        return VK_FORMAT_A2B10G10R10_SNORM_PACK32;
    }
    if (attribute.type == AttributeType::Unorm8x4) {
        return VK_FORMAT_R8G8B8A8_UNORM;
    }
    switch (attribute.count) {
        case 1:
            return VK_FORMAT_R32_SFLOAT;
        case 2:
            return VK_FORMAT_R32G32_SFLOAT;
        case 3:
            return VK_FORMAT_R32G32B32_SFLOAT;
        default:
            return VK_FORMAT_R32G32B32A32_SFLOAT;
    }
}

VkPrimitiveTopology vkTopology(const Topology topology) {
    return topology == Topology::TriangleStrip ?
               VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP :
               VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}

// Everything that makes two pipelines differ.
void fillKey(std::vector<uint32_t>& key, const uint32_t program,
             const Topology topology, const PipelineState& state,
             const DrawState& draw, const ActivePass& pass) {
    key.assign({
        program,
        static_cast<uint32_t>(topology),
        state.depthTest,
        static_cast<uint32_t>(state.depthFunc),
        state.depthWrite,
        state.colorWrite,
        state.blend,
        static_cast<uint32_t>(state.blendMode),
        static_cast<uint32_t>(state.cull),
        static_cast<uint32_t>(state.frontFace),
        static_cast<uint32_t>(pass.flip),
        pass.colorCount,
        static_cast<uint32_t>(pass.depth),
        draw.polygonOffset,
        draw.layout.stride,
    });
    for (uint32_t i = 0; i < pass.colorCount; i++) {
        key.push_back(static_cast<uint32_t>(pass.colors[i]));
        key.push_back(draw.colorMasks[i]);
    }
    for (const auto& attribute : draw.layout.attributes) {
        key.push_back(attribute.location);
        key.push_back(static_cast<uint32_t>(attribute.type));
        key.push_back(static_cast<uint32_t>(attribute.count));
        key.push_back(attribute.offset);
    }
}

VkPipeline buildPipeline(const Program& program, const ProgramLayout& layout,
                         const Topology topology, const PipelineState& state,
                         const DrawState& draw, const ActivePass& pass) {
    std::vector<VkPipelineShaderStageCreateInfo> stages;
    const Stage*                                 vertex = nullptr;
    for (const Stage* stage : program.stages) {
        VkPipelineShaderStageCreateInfo info{
            VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO
        };
        info.stage  = stage->stage;
        info.module = stage->module;
        info.pName  = stage->entry.c_str();
        stages.push_back(info);
        if (stage->stage == VK_SHADER_STAGE_VERTEX_BIT) {
            vertex = stage;
        }
    }

    // The attributes the vertex stage reads, from the vertex array.
    std::vector<VkVertexInputAttributeDescription> attributes;
    if (vertex != nullptr) {
        for (const StageInput& input : vertex->inputs) {
            const auto found =
                std::ranges::find(draw.layout.attributes, input.location,
                                  &VertexAttribute::location);
            if (found == draw.layout.attributes.end()) {
                SPONGE_GPU_ERROR("{}: the vertex array has no attribute {}",
                                 program.name, input.location);
                return VK_NULL_HANDLE;
            }
            attributes.push_back(
                { input.location, 0, attributeFormat(*found), found->offset });
        }
    }
    const VkVertexInputBindingDescription binding{
        0, draw.layout.stride, VK_VERTEX_INPUT_RATE_VERTEX
    };
    VkPipelineVertexInputStateCreateInfo vertexInput{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO
    };
    vertexInput.vertexBindingDescriptionCount = attributes.empty() ? 0 : 1;
    vertexInput.pVertexBindingDescriptions    = &binding;
    vertexInput.vertexAttributeDescriptionCount =
        static_cast<uint32_t>(attributes.size());
    vertexInput.pVertexAttributeDescriptions = attributes.data();

    VkPipelineInputAssemblyStateCreateInfo assembly{
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO
    };
    assembly.topology = vkTopology(topology);

    VkPipelineViewportStateCreateInfo viewport{
        VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO
    };
    viewport.viewportCount = 1;
    viewport.scissorCount  = 1;

    // Vulkan judges the winding in framebuffer space. An offscreen image has
    // row 0 at the bottom of the picture, so a face that is counter clockwise
    // in the picture reads clockwise. The negative viewport of the swapchain
    // pass flips it back.
    const bool pictureCcw = state.frontFace == FrontFace::CounterClockwise;
    const bool flipped    = pass.flip == PassFlip::Flipped;
    VkPipelineRasterizationStateCreateInfo raster{
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO
    };
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode    = state.cull == CullMode::Back ? VK_CULL_MODE_BACK_BIT :
                                                        VK_CULL_MODE_NONE;
    raster.frontFace = pictureCcw == flipped ? VK_FRONT_FACE_COUNTER_CLOCKWISE :
                                               VK_FRONT_FACE_CLOCKWISE;
    raster.depthBiasEnable = draw.polygonOffset ? VK_TRUE : VK_FALSE;
    raster.lineWidth       = 1.F;

    VkPipelineMultisampleStateCreateInfo multisample{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO
    };
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depth{
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO
    };
    depth.depthTestEnable  = state.depthTest ? VK_TRUE : VK_FALSE;
    depth.depthWriteEnable = state.depthWrite ? VK_TRUE : VK_FALSE;
    depth.depthCompareOp   = state.depthFunc == DepthFunc::Less ?
                                 VK_COMPARE_OP_LESS :
                                 VK_COMPARE_OP_LESS_OR_EQUAL;

    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable         = state.blend ? VK_TRUE : VK_FALSE;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp        = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alphaBlendOp        = VK_BLEND_OP_ADD;
    if (state.blendMode == BlendMode::DualSourceText) {
        // Source 1 colour and one minus source 1 colour, for colour and
        // alpha alike.
        blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC1_COLOR;
        blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC1_ALPHA;
        blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
    }
    std::vector<VkPipelineColorBlendAttachmentState> blends(pass.colorCount,
                                                            blend);
    for (uint32_t i = 0; i < pass.colorCount; i++) {
        blends[i].colorWriteMask = state.colorWrite ? draw.colorMasks[i] : 0;
    }
    VkPipelineColorBlendStateCreateInfo blendState{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO
    };
    blendState.attachmentCount = pass.colorCount;
    blendState.pAttachments    = blends.data();

    VkPipelineDynamicStateCreateInfo dynamic{
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO
    };
    dynamic.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
    dynamic.pDynamicStates    = dynamicStates.data();

    VkPipelineRenderingCreateInfo rendering{
        VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO
    };
    rendering.colorAttachmentCount    = pass.colorCount;
    rendering.pColorAttachmentFormats = pass.colors.data();
    rendering.depthAttachmentFormat   = pass.depth;

    VkGraphicsPipelineCreateInfo info{
        VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO
    };
    info.pNext               = &rendering;
    info.stageCount          = static_cast<uint32_t>(stages.size());
    info.pStages             = stages.data();
    info.pVertexInputState   = &vertexInput;
    info.pInputAssemblyState = &assembly;
    info.pViewportState      = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState   = &multisample;
    info.pDepthStencilState  = &depth;
    info.pColorBlendState    = &blendState;
    info.pDynamicState       = &dynamic;
    info.layout              = layout.layout;

    auto&      table    = tables();
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(vulkan::state().device.device, table.cache, 1,
                                  &info, nullptr, &pipeline) != VK_SUCCESS) {
        SPONGE_GPU_ERROR("Pipeline for {} failed", program.name);
        return VK_NULL_HANDLE;
    }
    return pipeline;
}

void ensureCache(Tables& table) {
    if (table.cache != VK_NULL_HANDLE) {
        return;
    }
    VkPipelineCacheCreateInfo info{
        VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO
    };
    vkCreatePipelineCache(state().device.device, &info, nullptr, &table.cache);
}

}  // namespace

bool computePipelineFor(DrawPipeline& out) {
    const DrawState& draw = drawState();
    Program          program;
    if (!findProgram(draw.program, program)) {
        return false;
    }
    if (program.stages.size() != 1 ||
        program.stages.front()->stage != VK_SHADER_STAGE_COMPUTE_BIT) {
        SPONGE_GPU_ERROR("{} is not a compute program", program.name);
        return false;
    }

    auto&                  table = tables();
    const std::scoped_lock lock(table.mutex);
    ensureCache(table);

    const ProgramLayout&        layout = layoutOf(draw.program, program);
    const std::vector<uint32_t> key{ draw.program };
    auto                        found = table.pipelines.find(key);
    if (found == table.pipelines.end()) {
        const Stage*                stage = program.stages.front();
        VkComputePipelineCreateInfo info{
            VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO
        };
        info.stage  = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                        nullptr,
                        0,
                        VK_SHADER_STAGE_COMPUTE_BIT,
                        stage->module,
                        stage->entry.c_str(),
                        nullptr };
        info.layout = layout.layout;
        VkPipeline pipeline = VK_NULL_HANDLE;
        if (vkCreateComputePipelines(state().device.device, table.cache, 1,
                                     &info, nullptr, &pipeline) != VK_SUCCESS) {
            SPONGE_GPU_ERROR("Pipeline for {} failed", program.name);
            return false;
        }
        found = table.pipelines.emplace(key, pipeline).first;
    }
    out = { found->second, layout.layout, layout.bindings };
    return true;
}

bool pipelineFor(const Topology topology, DrawPipeline& out) {
    const DrawState& draw  = drawState();
    auto&            table = tables();
    {
        const std::scoped_lock lock(table.mutex);
        fillKey(table.scratchKey, draw.program, topology, currentState(), draw,
                state().pass);
        if (table.lastValid && table.scratchKey == table.lastKey) {
            out = table.last;
            return true;
        }
    }

    Program program;
    if (!findProgram(draw.program, program)) {
        return false;
    }

    const std::scoped_lock lock(table.mutex);
    ensureCache(table);

    const ProgramLayout& layout = layoutOf(draw.program, program);
    const auto&          key    = table.scratchKey;
    auto                 found  = table.pipelines.find(key);
    if (found == table.pipelines.end()) {
        const VkPipeline pipeline = buildPipeline(
            program, layout, topology, currentState(), draw, state().pass);
        if (pipeline == VK_NULL_HANDLE) {
            return false;
        }
        found = table.pipelines.emplace(key, pipeline).first;
    }
    out             = { found->second, layout.layout, layout.bindings };
    table.lastKey   = key;
    table.last      = out;
    table.lastValid = true;
    return true;
}

void destroyProgramPipelines(const uint32_t program) {
    auto&                  table = tables();
    const std::scoped_lock lock(table.mutex);
    const VkDevice         device = state().device.device;
    table.lastValid               = false;
    for (auto it = table.pipelines.begin(); it != table.pipelines.end();) {
        if (it->first.front() != program) {
            ++it;
            continue;
        }
        vkDestroyPipeline(device, it->second, nullptr);
        it = table.pipelines.erase(it);
    }
    const auto layout = table.layouts.find(program);
    if (layout != table.layouts.end()) {
        vkDestroyPipelineLayout(device, layout->second.layout, nullptr);
        vkDestroyDescriptorSetLayout(device, layout->second.setLayout, nullptr);
        table.layouts.erase(layout);
    }
}

void destroyAllPipelines() {
    auto&                  table = tables();
    const std::scoped_lock lock(table.mutex);
    const VkDevice         device = state().device.device;
    table.lastValid               = false;
    for (const auto& entry : table.pipelines) {
        vkDestroyPipeline(device, entry.second, nullptr);
    }
    table.pipelines.clear();
    for (const auto& entry : table.layouts) {
        vkDestroyPipelineLayout(device, entry.second.layout, nullptr);
        vkDestroyDescriptorSetLayout(device, entry.second.setLayout, nullptr);
    }
    table.layouts.clear();
    vkDestroyPipelineCache(device, table.cache, nullptr);
    table.cache = VK_NULL_HANDLE;
}

}  // namespace sponge::gpu::vulkan
