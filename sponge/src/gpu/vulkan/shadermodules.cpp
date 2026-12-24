#include "gpu/vulkan/shadermodules.hpp"

#include "gpu/shaderutils.hpp"
#include "logging/log.hpp"

#include <spirv_reflect.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <mutex>

namespace sponge::gpu::vulkan {

namespace {

// Slang puts every resource in set 0. The backend binds one descriptor set.
constexpr uint32_t expectedSet = 0;

constexpr std::string_view arrayWrapperMember = "data";

struct Cache {
    std::mutex                                mutex;
    std::map<std::string, Stage, std::less<>> stages;
};

// Never destroyed, like the other tables.
Cache& cache() {
    static Cache& instance = *new Cache;
    return instance;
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

// Slang adds "_N" to a name that clashes: "color_0". The shader code does not
// use the suffix.
std::string withoutSuffix(std::string name) {
    const auto underscore = name.rfind('_');
    if (underscore == std::string::npos || underscore + 1 == name.size()) {
        return name;
    }
    const bool digits = std::all_of(
        name.begin() + static_cast<std::ptrdiff_t>(underscore) + 1, name.end(),
        [](const unsigned char c) { return std::isdigit(c) != 0; });
    if (digits) {
        name.erase(underscore);
    }
    return name;
}

void collectMembers(const SpvReflectBlockVariable& block,
                    const std::string& prefix, const uint32_t elementOffset,
                    std::vector<BlockMember>& out) {
    for (uint32_t i = 0; i < block.member_count; i++) {
        const SpvReflectBlockVariable& named = block.members[i];
        const std::string              name =
            prefix + withoutSuffix(named.name != nullptr ? named.name : "");

        // Slang wraps a fixed size array in a struct with one member, "data".
        // The shader code uses the array by the name of the wrapper.
        const SpvReflectBlockVariable* source = &named;
        if (named.member_count == 1 && named.array.dims_count == 0 &&
            withoutSuffix(named.members[0].name != nullptr ?
                              named.members[0].name :
                              "") == arrayWrapperMember) {
            source = &named.members[0];
        }
        const SpvReflectBlockVariable& member = *source;
        const uint32_t offset = member.absolute_offset + elementOffset;

        const bool isArray  = member.array.dims_count > 0;
        const bool isStruct = member.member_count > 0;
        if (!isStruct) {
            out.push_back(
                { isArray ? name + "[0]" : name, offset, member.size });
            continue;
        }
        if (!isArray) {
            collectMembers(member, name + ".", elementOffset, out);
            continue;
        }
        // An array of structs lists every element.
        const uint32_t count = member.array.dims[0];
        for (uint32_t element = 0; element < count; element++) {
            collectMembers(member, name + "[" + std::to_string(element) + "].",
                           elementOffset + element * member.array.stride, out);
        }
    }
}

void collectInputs(SpvReflectShaderModule& reflection, Stage& stage) {
    uint32_t count = 0;
    spvReflectEnumerateInputVariables(&reflection, &count, nullptr);
    std::vector<SpvReflectInterfaceVariable*> found(count);
    spvReflectEnumerateInputVariables(&reflection, &count, found.data());
    for (const SpvReflectInterfaceVariable* input : found) {
        if ((input->decoration_flags & SPV_REFLECT_DECORATION_BUILT_IN) != 0) {
            continue;
        }
        stage.inputs.push_back(
            { input->location, static_cast<VkFormat>(input->format) });
    }
    std::ranges::sort(stage.inputs, {}, &StageInput::location);
}

bool reflect(const std::vector<uint32_t>& spirv, Stage& stage) {
    SpvReflectShaderModule reflection{};
    if (spvReflectCreateShaderModule(spirv.size() * sizeof(uint32_t),
                                     spirv.data(), &reflection) !=
        SPV_REFLECT_RESULT_SUCCESS) {
        SPONGE_GPU_ERROR("{}: reflection failed", stage.name);
        return false;
    }
    stage.stage = static_cast<VkShaderStageFlagBits>(reflection.shader_stage);
    stage.entry = reflection.entry_point_name;

    uint32_t count = 0;
    spvReflectEnumerateDescriptorBindings(&reflection, &count, nullptr);
    std::vector<SpvReflectDescriptorBinding*> found(count);
    spvReflectEnumerateDescriptorBindings(&reflection, &count, found.data());
    collectInputs(reflection, stage);

    bool ok = true;
    for (const SpvReflectDescriptorBinding* binding : found) {
        if (binding->set != expectedSet) {
            SPONGE_GPU_ERROR("{}: binding {} is in set {}", stage.name,
                             binding->binding, binding->set);
            ok = false;
            continue;
        }
        StageBinding entry;
        entry.binding = binding->binding;
        entry.type    = static_cast<VkDescriptorType>(binding->descriptor_type);
        entry.count   = binding->count;
        entry.name    = binding->name != nullptr ? binding->name : "";
        entry.imageViewType = viewTypeOf(*binding);
        entry.blockSize     = binding->block.size;
        collectMembers(binding->block, "", 0, entry.members);
        stage.bindings.push_back(std::move(entry));
    }
    spvReflectDestroyShaderModule(&reflection);
    return ok;
}

}  // namespace

const Stage* findStage(const std::string_view name) {
    auto&                  c = cache();
    const std::scoped_lock lock(c.mutex);
    if (const auto it = c.stages.find(name); it != c.stages.end()) {
        return &it->second;
    }

    const auto& sources = shaderSources();
    const auto  source  = sources.find(std::string{ name });
    if (source == sources.end()) {
        SPONGE_GPU_ERROR("Shader pack has no stage named {}", name);
        return nullptr;
    }
    const auto& spirv = source->second.spirv;

    Stage stage;
    stage.name = name;
    if (spirv.empty() || !reflect(spirv, stage)) {
        SPONGE_GPU_ERROR("Stage {} has no usable SPIR-V", name);
        return nullptr;
    }

    VkShaderModuleCreateInfo info{
        VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO
    };
    info.codeSize = spirv.size() * sizeof(uint32_t);
    info.pCode    = spirv.data();
    if (vkCreateShaderModule(state().device.device, &info, nullptr,
                             &stage.module) != VK_SUCCESS) {
        SPONGE_GPU_ERROR("{}: vkCreateShaderModule failed", name);
        return nullptr;
    }
    return &c.stages.emplace(std::string{ name }, std::move(stage))
                .first->second;
}

void destroyAllStages() {
    auto&                  c = cache();
    const std::scoped_lock lock(c.mutex);
    for (auto& entry : c.stages) {
        vkDestroyShaderModule(state().device.device, entry.second.module,
                              nullptr);
    }
    c.stages.clear();
}

}  // namespace sponge::gpu::vulkan
