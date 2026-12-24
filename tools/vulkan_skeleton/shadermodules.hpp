#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace skeleton {

struct BlockMember {
    std::string name;
    uint32_t    offset = 0;  // bytes from the start of the block
    uint32_t    size   = 0;
};

struct StageInput {
    uint32_t location = 0;
    VkFormat format   = VK_FORMAT_UNDEFINED;
};

struct ReflectedBinding {
    uint32_t                 set     = 0;
    uint32_t                 binding = 0;
    VkDescriptorType         type    = VK_DESCRIPTOR_TYPE_SAMPLER;
    uint32_t                 count   = 1;
    std::string              name;
    uint32_t                 blockSize = 0;  // uniform and storage blocks
    std::vector<BlockMember> members;
    // For sampled images: the view type the shader declares (2D, 2D array,
    // cube, cube array).
    VkImageViewType imageViewType = VK_IMAGE_VIEW_TYPE_2D;
};

struct ShaderModule {
    std::string                   name;
    VkShaderStageFlagBits         stage = VK_SHADER_STAGE_VERTEX_BIT;
    std::string                   entry;
    VkShaderModule                module = VK_NULL_HANDLE;
    VkDescriptorSetLayout         layout = VK_NULL_HANDLE;
    std::vector<ReflectedBinding> bindings;
    std::vector<StageInput>       inputs;  // sorted by location
};

// Reads the shader pack, reflects every SPIR-V stage and creates a shader
// module and a descriptor set layout for it. Returns false and logs on the
// first failure.
bool loadShaderModules(VkDevice device, const std::filesystem::path& pack,
                       std::vector<ShaderModule>& out);

// Logs the reflected inputs and bindings of the stages whose name starts with
// `prefix`. Does nothing for an empty prefix.
void describeShaders(const std::vector<ShaderModule>& modules,
                     const std::string&               prefix);

void destroyShaderModules(VkDevice device, std::vector<ShaderModule>& modules);

}  // namespace skeleton
