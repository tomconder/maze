#include "pipeline.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <map>
#include <span>
#include <vector>

namespace skeleton {

namespace {

constexpr uint32_t floatBytes = 4;

// Slang gives float vertex inputs only. Returns 0 for any other format.
uint32_t formatBytes(VkFormat format) {
    switch (format) {
        case VK_FORMAT_R32_SFLOAT:
            return 1 * floatBytes;
        case VK_FORMAT_R32G32_SFLOAT:
            return 2 * floatBytes;
        case VK_FORMAT_R32G32B32_SFLOAT:
            return 3 * floatBytes;
        case VK_FORMAT_R32G32B32A32_SFLOAT:
            return 4 * floatBytes;
        default:
            return 0;
    }
}

VkPipelineShaderStageCreateInfo stageInfo(const ShaderModule& shader) {
    VkPipelineShaderStageCreateInfo info{
        VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO
    };
    info.stage  = shader.stage;
    info.module = shader.module;
    info.pName  = shader.entry.c_str();
    return info;
}

// A binding used by both stages becomes one binding with both stage flags.
VkDescriptorSetLayout
    createSetLayout(VkDevice                             device,
                    std::span<const ShaderModule* const> stages) {
    std::map<uint32_t, VkDescriptorSetLayoutBinding> merged;
    for (const ShaderModule* shader : stages) {
        for (const ReflectedBinding& binding : shader->bindings) {
            VkDescriptorSetLayoutBinding& entry = merged[binding.binding];
            entry.binding                       = binding.binding;
            entry.descriptorType                = binding.type;
            entry.descriptorCount               = binding.count;
            entry.stageFlags |= shader->stage;
        }
    }
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (const auto& [index, binding] : merged) {
        bindings.push_back(binding);
    }
    VkDescriptorSetLayoutCreateInfo info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO
    };
    info.bindingCount            = static_cast<uint32_t>(bindings.size());
    info.pBindings               = bindings.data();
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    vkCreateDescriptorSetLayout(device, &info, nullptr, &layout);
    return layout;
}

}  // namespace

VkViewport makeViewport(VkExtent2D extent, RenderTarget target) {
    const auto width  = static_cast<float>(extent.width);
    const auto height = static_cast<float>(extent.height);
    if (target == RenderTarget::Swapchain) {
        return { 0.F, height, width, -height, 0.F, 1.F };
    }
    return { 0.F, 0.F, width, height, 0.F, 1.F };
}

Pipeline createGraphicsPipeline(VkDevice device, const ShaderModule& vertex,
                                const ShaderModule& fragment,
                                VkFormat colorFormat, RenderTarget target,
                                const PipelineState& state,
                                VkPipelineCache      cache) {
    Pipeline result;

    const std::array<const ShaderModule*, 2> stages{ &vertex, &fragment };
    result.setLayout = createSetLayout(device, stages);

    VkPipelineLayoutCreateInfo layoutInfo{
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO
    };
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts    = &result.setLayout;
    vkCreatePipelineLayout(device, &layoutInfo, nullptr, &result.layout);

    std::vector<VkVertexInputAttributeDescription> attributes;
    uint32_t                                       stride = 0;
    for (const StageInput& input : vertex.inputs) {
        const uint32_t bytes = formatBytes(input.format);
        if (bytes == 0) {
            spdlog::error("{}: input {} has an unsupported format {}",
                          vertex.name, input.location,
                          static_cast<int>(input.format));
            destroyPipeline(device, result);
            return {};
        }
        attributes.push_back({ input.location, 0, input.format, stride });
        stride += bytes;
    }
    if (state.vertexStride > 0) {
        stride = state.vertexStride;
    }
    const VkVertexInputBindingDescription vertexBinding{
        0, stride, VK_VERTEX_INPUT_RATE_VERTEX
    };
    VkPipelineVertexInputStateCreateInfo vertexInput{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO
    };
    vertexInput.vertexBindingDescriptionCount = stride > 0 ? 1 : 0;
    vertexInput.pVertexBindingDescriptions    = &vertexBinding;
    vertexInput.vertexAttributeDescriptionCount =
        static_cast<uint32_t>(attributes.size());
    vertexInput.pVertexAttributeDescriptions = attributes.data();

    VkPipelineInputAssemblyStateCreateInfo assembly{
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO
    };
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewport{
        VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO
    };
    viewport.viewportCount = 1;
    viewport.scissorCount  = 1;

    VkPipelineRasterizationStateCreateInfo raster{
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO
    };
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode    = state.cull == CullMode::Back ? VK_CULL_MODE_BACK_BIT :
                                                        VK_CULL_MODE_NONE;
    // Vulkan judges the winding in framebuffer space. A picture that is
    // counter clockwise with y up reads clockwise in an offscreen image, and
    // the negative viewport of the swapchain pass flips it back.
    raster.frontFace = target == RenderTarget::Swapchain ?
                           VK_FRONT_FACE_COUNTER_CLOCKWISE :
                           VK_FRONT_FACE_CLOCKWISE;
    raster.lineWidth = 1.F;

    VkPipelineMultisampleStateCreateInfo multisample{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO
    };
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthState{
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO
    };
    if (state.depth == DepthMode::LessAndWrite) {
        depthState.depthTestEnable  = VK_TRUE;
        depthState.depthWriteEnable = VK_TRUE;
        depthState.depthCompareOp   = VK_COMPARE_OP_LESS;
    }
    if (state.depth == DepthMode::LessEqualTest) {
        depthState.depthTestEnable  = VK_TRUE;
        depthState.depthWriteEnable = VK_FALSE;
        depthState.depthCompareOp   = VK_COMPARE_OP_LESS_OR_EQUAL;
    }

    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable         = VK_TRUE;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp        = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alphaBlendOp        = VK_BLEND_OP_ADD;
    if (state.blend == BlendMode::Off) {
        blend.blendEnable = VK_FALSE;
    }
    if (state.blend == BlendMode::DualSourceText) {
        // The same factors as the GL renderer: glBlendFunc(SRC1_COLOR,
        // ONE_MINUS_SRC1_COLOR) sets colour and alpha alike.
        blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC1_COLOR;
        blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC1_ALPHA;
        blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
    }
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (state.colorWrite == ColorWrite::None) {
        blend.colorWriteMask = 0;
    }
    VkPipelineColorBlendStateCreateInfo blendState{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO
    };
    std::vector<VkFormat> colorFormats{ colorFormat };
    colorFormats.insert(colorFormats.end(), state.extraColors.begin(),
                        state.extraColors.end());
    const std::vector<VkPipelineColorBlendAttachmentState> blends(
        colorFormats.size(), blend);
    blendState.attachmentCount = static_cast<uint32_t>(blends.size());
    blendState.pAttachments    = blends.data();

    constexpr std::array<VkDynamicState, 2> dynamicStates{
        VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR
    };
    VkPipelineDynamicStateCreateInfo dynamic{
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO
    };
    dynamic.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
    dynamic.pDynamicStates    = dynamicStates.data();

    VkPipelineRenderingCreateInfo rendering{
        VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO
    };
    rendering.colorAttachmentCount = static_cast<uint32_t>(colorFormats.size());
    rendering.pColorAttachmentFormats = colorFormats.data();
    if (state.depth != DepthMode::Off) {
        rendering.depthAttachmentFormat = depthFormat;
    }

    const std::array<VkPipelineShaderStageCreateInfo, 2> shaderStages{
        stageInfo(vertex), stageInfo(fragment)
    };
    VkGraphicsPipelineCreateInfo info{
        VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO
    };
    info.pNext               = &rendering;
    info.stageCount          = static_cast<uint32_t>(shaderStages.size());
    info.pStages             = shaderStages.data();
    info.pVertexInputState   = &vertexInput;
    info.pInputAssemblyState = &assembly;
    info.pViewportState      = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState   = &multisample;
    info.pDepthStencilState  = &depthState;
    info.pColorBlendState    = &blendState;
    info.pDynamicState       = &dynamic;
    info.layout              = result.layout;
    if (vkCreateGraphicsPipelines(device, cache, 1, &info, nullptr,
                                  &result.pipeline) != VK_SUCCESS) {
        spdlog::error("vkCreateGraphicsPipelines failed for {}", vertex.name);
        destroyPipeline(device, result);
        return {};
    }
    return result;
}

void destroyPipeline(VkDevice device, Pipeline& pipeline) {
    vkDestroyPipeline(device, pipeline.pipeline, nullptr);
    vkDestroyPipelineLayout(device, pipeline.layout, nullptr);
    vkDestroyDescriptorSetLayout(device, pipeline.setLayout, nullptr);
    pipeline = {};
}

}  // namespace skeleton
