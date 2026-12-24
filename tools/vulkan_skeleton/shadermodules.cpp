#include "shadermodules.hpp"

#include "asset/format/shaderpack.hpp"

#include <spdlog/spdlog.h>
#include <spirv_reflect.h>

#include <algorithm>
#include <fstream>
#include <iterator>

namespace skeleton {

namespace {

// Slang puts every resource in set 0 (checked in the yeschef tests). The
// backend binds one descriptor set per pipeline.
constexpr uint32_t expectedSet = 0;

std::vector<uint8_t> readFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(file),
             std::istreambuf_iterator<char>() };
}

VkImageViewType viewTypeOf(const SpvReflectDescriptorBinding& binding) {
    const bool arrayed = binding.image.arrayed != 0;
    switch (binding.image.dim) {
        case SpvDimCube:
            return arrayed ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY :
                             VK_IMAGE_VIEW_TYPE_CUBE;
        case SpvDim3D:
            return VK_IMAGE_VIEW_TYPE_3D;
        default:
            return arrayed ? VK_IMAGE_VIEW_TYPE_2D_ARRAY :
                             VK_IMAGE_VIEW_TYPE_2D;
    }
}

void collectMembers(const SpvReflectBlockVariable& block,
                    std::vector<BlockMember>&      out) {
    for (uint32_t i = 0; i < block.member_count; i++) {
        const SpvReflectBlockVariable& member = block.members[i];
        if (member.member_count > 0) {
            collectMembers(member, out);
            continue;
        }
        out.push_back({ member.name != nullptr ? member.name : "",
                        member.absolute_offset, member.size });
    }
}

void collectInputs(SpvReflectShaderModule& reflection, ShaderModule& shader) {
    uint32_t count = 0;
    spvReflectEnumerateInputVariables(&reflection, &count, nullptr);
    std::vector<SpvReflectInterfaceVariable*> found(count);
    spvReflectEnumerateInputVariables(&reflection, &count, found.data());
    for (const SpvReflectInterfaceVariable* input : found) {
        if ((input->decoration_flags & SPV_REFLECT_DECORATION_BUILT_IN) != 0) {
            continue;
        }
        shader.inputs.push_back(
            { input->location, static_cast<VkFormat>(input->format) });
    }
    std::ranges::sort(shader.inputs, {}, &StageInput::location);
}

bool reflect(const std::vector<uint32_t>& spirv, ShaderModule& shader) {
    SpvReflectShaderModule reflection{};
    if (spvReflectCreateShaderModule(spirv.size() * sizeof(uint32_t),
                                     spirv.data(), &reflection) !=
        SPV_REFLECT_RESULT_SUCCESS) {
        spdlog::error("{}: spirv-reflect failed", shader.name);
        return false;
    }

    shader.stage = static_cast<VkShaderStageFlagBits>(reflection.shader_stage);
    shader.entry = reflection.entry_point_name;

    uint32_t count = 0;
    spvReflectEnumerateDescriptorBindings(&reflection, &count, nullptr);
    std::vector<SpvReflectDescriptorBinding*> found(count);
    spvReflectEnumerateDescriptorBindings(&reflection, &count, found.data());

    collectInputs(reflection, shader);

    bool ok = true;
    for (const SpvReflectDescriptorBinding* binding : found) {
        if (binding->set != expectedSet) {
            spdlog::error("{}: binding {} is in set {}", shader.name,
                          binding->binding, binding->set);
            ok = false;
            continue;
        }
        ReflectedBinding entry{
            binding->set, binding->binding,
            static_cast<VkDescriptorType>(binding->descriptor_type),
            binding->count, binding->name != nullptr ? binding->name : ""
        };
        entry.imageViewType = viewTypeOf(*binding);
        entry.blockSize     = binding->block.size;
        collectMembers(binding->block, entry.members);
        shader.bindings.push_back(std::move(entry));
    }
    spvReflectDestroyShaderModule(&reflection);
    return ok;
}

bool createObjects(VkDevice device, const std::vector<uint32_t>& spirv,
                   ShaderModule& shader) {
    VkShaderModuleCreateInfo moduleInfo{
        VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO
    };
    moduleInfo.codeSize = spirv.size() * sizeof(uint32_t);
    moduleInfo.pCode    = spirv.data();
    if (vkCreateShaderModule(device, &moduleInfo, nullptr, &shader.module) !=
        VK_SUCCESS) {
        spdlog::error("{}: vkCreateShaderModule failed", shader.name);
        return false;
    }

    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (const ReflectedBinding& binding : shader.bindings) {
        VkDescriptorSetLayoutBinding entry{};
        entry.binding         = binding.binding;
        entry.descriptorType  = binding.type;
        entry.descriptorCount = binding.count;
        entry.stageFlags      = shader.stage;
        bindings.push_back(entry);
    }
    VkDescriptorSetLayoutCreateInfo layoutInfo{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO
    };
    layoutInfo.bindingCount = static_cast<uint32_t>(bindings.size());
    layoutInfo.pBindings    = bindings.data();
    if (vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr,
                                    &shader.layout) != VK_SUCCESS) {
        spdlog::error("{}: vkCreateDescriptorSetLayout failed", shader.name);
        return false;
    }
    return true;
}

}  // namespace

bool loadShaderModules(VkDevice device, const std::filesystem::path& pack,
                       std::vector<ShaderModule>& out) {
    const std::vector<uint8_t> bytes = readFile(pack);
    if (bytes.empty()) {
        spdlog::error("Cannot read {}", pack.string());
        return false;
    }

    std::string error;
    const auto  stages =
        sponge::asset::shaderpack::read(bytes, pack.string(), error);
    if (!error.empty()) {
        spdlog::error("{}", error);
        return false;
    }

    std::vector<std::string> names;
    for (const auto& [name, stage] : stages) {
        names.push_back(name);
    }
    std::ranges::sort(names);

    for (const std::string& name : names) {
        ShaderModule shader;
        shader.name       = name;
        const auto& spirv = stages.at(name).spirv;
        // Keep the shader in the list before it is complete, so the caller
        // destroys what was created when a later step fails.
        out.push_back(shader);
        if (!reflect(spirv, out.back()) ||
            !createObjects(device, spirv, out.back())) {
            return false;
        }
    }
    return true;
}

void destroyShaderModules(VkDevice device, std::vector<ShaderModule>& modules) {
    for (ShaderModule& shader : modules) {
        vkDestroyDescriptorSetLayout(device, shader.layout, nullptr);
        vkDestroyShaderModule(device, shader.module, nullptr);
    }
    modules.clear();
}

void describeShaders(const std::vector<ShaderModule>& modules,
                     const std::string&               prefix) {
    if (prefix.empty()) {
        return;
    }
    for (const ShaderModule& shader : modules) {
        if (!shader.name.starts_with(prefix)) {
            continue;
        }
        spdlog::info("{}", shader.name);
        for (const StageInput& input : shader.inputs) {
            spdlog::info("  input {} format {}", input.location,
                         static_cast<int>(input.format));
        }
        for (const ReflectedBinding& binding : shader.bindings) {
            spdlog::info(
                "  binding {} {} type {} view {} block {} bytes",
                binding.binding, binding.name, static_cast<int>(binding.type),
                static_cast<int>(binding.imageViewType), binding.blockSize);
            for (const BlockMember& member : binding.members) {
                spdlog::info("    {} offset {} size {}", member.name,
                             member.offset, member.size);
            }
        }
    }
}

}  // namespace skeleton
