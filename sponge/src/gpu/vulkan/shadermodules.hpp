#pragma once

// The SPIR-V stages of the shader pack, with what reflection finds in them.
// Only gpu/vulkan includes this header.

#include "gpu/vulkan/vulkan.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sponge::gpu::vulkan {

// A member of a uniform block, by the name the shader code uses: "light.color",
// "lights[1].color". An array of scalars, vectors or matrices is listed as
// "name[0]" and holds the whole array.
struct BlockMember {
    std::string name;
    uint32_t    offset = 0;
    uint32_t    size   = 0;
};

struct StageInput {
    uint32_t location = 0;
    VkFormat format   = VK_FORMAT_UNDEFINED;
};

struct StageBinding {
    uint32_t         binding = 0;
    VkDescriptorType type    = VK_DESCRIPTOR_TYPE_SAMPLER;
    uint32_t         count   = 1;
    std::string      name;
    uint32_t         blockSize = 0;
    // For a sampled image: the view type the shader declares.
    VkImageViewType          imageViewType = VK_IMAGE_VIEW_TYPE_2D;
    std::vector<BlockMember> members;
};

struct Stage {
    std::string               name;
    std::string               entry;
    VkShaderStageFlagBits     stage  = VK_SHADER_STAGE_VERTEX_BIT;
    VkShaderModule            module = VK_NULL_HANDLE;
    std::vector<StageBinding> bindings;
    std::vector<StageInput>   inputs;
};

// The stage of the pack with this name. The module is made on the first call.
// Returns null and logs if the pack has no such stage or it does not load. Any
// thread may call it.
const Stage* findStage(std::string_view name);

// Frees every module. Call it before the device goes.
void destroyAllStages();

}  // namespace sponge::gpu::vulkan
