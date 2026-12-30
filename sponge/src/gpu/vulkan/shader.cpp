#include "gpu/shader.hpp"

#include "debug/profiler.hpp"
#include "gpu/deletionqueue.hpp"
#include "gpu/hazardcheck.hpp"
#include "gpu/vulkan/drawstate.hpp"
#include "gpu/vulkan/programs.hpp"
#include "logging/log.hpp"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

namespace sponge::gpu {

namespace {

namespace vk = vulkan;

struct ProgramTable {
    std::mutex                                mutex;
    std::unordered_map<uint32_t, vk::Program> programs;
    uint32_t                                  next = 1;
};

// Never destroyed, like the other tables.
ProgramTable& programTable() {
    static ProgramTable& instance = *new ProgramTable;
    return instance;
}

}  // namespace

namespace vulkan {

uint32_t createProgram(Program program) {
    auto&                  table = programTable();
    const std::scoped_lock lock(table.mutex);
    table.programs.emplace(table.next, std::move(program));
    return table.next++;
}

bool findProgram(const uint32_t id, Program& out) {
    auto&                  table = programTable();
    const std::scoped_lock lock(table.mutex);
    const auto             found = table.programs.find(id);
    if (found == table.programs.end()) {
        return false;
    }
    out = found->second;
    return true;
}

void destroyProgram(const uint32_t id) {
    auto&                  table = programTable();
    const std::scoped_lock lock(table.mutex);
    table.programs.erase(id);
}

}  // namespace vulkan

Shader::Shader(const ShaderCreateInfo& createInfo) {
    assert(!createInfo.name.empty());
    shaderName = createInfo.name;

    vk::Program built;
    built.name = shaderName;

    std::vector<std::string> names;
    if (!createInfo.computeShader.empty()) {
        names.push_back(createInfo.computeShader);
    } else {
        assert(!createInfo.vertexShader.empty());
        assert(!createInfo.fragmentShader.empty());
        names.push_back(createInfo.vertexShader);
        names.push_back(createInfo.fragmentShader);
    }

    for (const auto& name : names) {
        SPONGE_GPU_INFO("Loading shader: [{}, {}]", shaderName, name);
        const vk::Stage* stage = vk::findStage(name);
        // The error is logged where the stage failed. Do not run on with a
        // program that draws nothing.
        if (stage == nullptr) {
            SPONGE_GPU_CRITICAL("Shader '{}' failed to build; aborting",
                                shaderName);
            std::exit(EXIT_FAILURE);
        }
        built.stages.push_back(stage);
    }

    // The uniform blocks of every stage, by binding. A block that two stages
    // read is one block.
    std::vector<const vk::StageBinding*> blocks;
    for (const vk::Stage* stage : built.stages) {
        for (const auto& binding : stage->bindings) {
            if (binding.type != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) {
                continue;
            }
            blocks.push_back(&binding);
        }
    }
    std::ranges::sort(blocks, {}, &vk::StageBinding::binding);

    for (const auto* binding : blocks) {
        if (!uboBlocks.empty() &&
            uboBlocks.back().binding == binding->binding) {
            auto& block = uboBlocks.back();
            block.size =
                std::max(block.size, static_cast<int32_t>(binding->blockSize));
            block.staging.resize(static_cast<size_t>(block.size), 0);
            for (const auto& member : binding->members) {
                block.offsets.emplace(member.name,
                                      static_cast<int32_t>(member.offset));
            }
            continue;
        }
        UBOBlock block;
        block.binding = binding->binding;
        block.size    = static_cast<int32_t>(binding->blockSize);
        block.staging.assign(static_cast<size_t>(block.size), 0);
        for (const auto& member : binding->members) {
            block.offsets.emplace(member.name,
                                  static_cast<int32_t>(member.offset));
            SPONGE_GPU_DEBUG("UBO block[{}] member: [{}] offset={} shader={}",
                             uboBlocks.size(), member.name, member.offset,
                             shaderName);
        }
        uboBlocks.push_back(std::move(block));
    }

    program = vk::createProgram(std::move(built));
}

Shader::~Shader() {
    unbindFromDraws();
    destroyLater(ObjectKind::Program, program);
}

void Shader::bind() const {
    SPONGE_PROFILE_SECTION("Shader::bind");
    checkNoPendingWrites();
    isBound = true;

    // The draws read the staging copies of the blocks.
    auto& draw   = vk::drawState();
    draw.program = program;
    draw.blocks.clear();
    for (const auto& block : uboBlocks) {
        draw.blocks.push_back({ block.binding, block.staging.data(),
                                static_cast<uint32_t>(block.size),
                                &block.dirty });
    }
}

void Shader::endBatch() const {
    batching = false;
}

void Shader::unbind() const {
    isBound = false;
    unbindFromDraws();
}

// The draw state must not keep pointers into a shader that is gone.
void Shader::unbindFromDraws() const {
    auto& draw = vk::drawState();
    if (draw.program == program) {
        draw.program = 0;
        draw.blocks.clear();
    }
}

void Shader::dispatch(const Barrier writes, const uint32_t groupsX,
                      const uint32_t groupsY, const uint32_t groupsZ) const {
    assert(program != 0);
    bind();
    vk::dispatchCompute(writes, groupsX, groupsY, groupsZ);
    noteWrite(writes);
    unbind();
}

void Shader::setBoolean(const std::string_view name, const bool value) const {
    const uint32_t v = value ? 1U : 0U;
    setInUBO(name, &v, sizeof(v));
}

void Shader::setFloat(const std::string_view name, const float value) const {
    setInUBO(name, &value, sizeof(value));
}

void Shader::setFloat2(const std::string_view name,
                       const glm::vec2&       value) const {
    setInUBO(name, glm::value_ptr(value), sizeof(value));
}

void Shader::setFloat3(const std::string_view name,
                       const glm::vec3&       value) const {
    setInUBO(name, glm::value_ptr(value), sizeof(float) * 3);
}

void Shader::setFloat4(const std::string_view name,
                       const glm::vec4&       value) const {
    setInUBO(name, glm::value_ptr(value), sizeof(value));
}

void Shader::setInteger(const std::string_view name, const int value) const {
    setInUBO(name, &value, sizeof(value));
}

void Shader::setMat4(const std::string_view name,
                     const glm::mat4&       value) const {
    setInUBO(name, glm::value_ptr(value), sizeof(value));
}

void Shader::setMat4Array(const std::string_view           name,
                          const std::span<const glm::mat4> values) const {
    const auto first = std::string(name) + "[0]";
    setInUBO(first, values.data(), values.size_bytes());
}

// The staging copy of a block is written here. A draw copies it to the frame's
// uniform memory.
void Shader::writeUBO(const UBOBlock& block, const int32_t offset,
                      const void* data, const size_t bytes) const {
    assert(static_cast<size_t>(offset) + bytes <= block.staging.size());
    std::memcpy(block.staging.data() + offset, data, bytes);
    block.dirty = true;
}

void Shader::setInUBO(const std::string_view name, const void* data,
                      const size_t bytes) const {
    SPONGE_PROFILE_SECTION("Shader::setInUBO");
    for (const auto& block : uboBlocks) {
        const auto it = block.offsets.find(name);
        if (it == block.offsets.end()) {
            continue;
        }
        writeUBO(block, it->second, data, bytes);
        return;
    }

    // Once per name: a draw loop would otherwise log on every call.
    if (missingUniforms.emplace(name).second) {
        SPONGE_GPU_WARN("Uniform block member not found: [{}, {}]", name,
                        program);
    }
}

Shader::UniformHandle Shader::findUniform(const std::string_view name) const {
    for (size_t i = 0; i < uboBlocks.size(); i++) {
        if (const auto it = uboBlocks[i].offsets.find(name);
            it != uboBlocks[i].offsets.end()) {
            return { static_cast<int32_t>(i), it->second };
        }
    }
    SPONGE_GPU_WARN("Uniform block member not found: [{}, {}]", name, program);
    return {};
}

void Shader::setBoolean(const UniformHandle handle, const bool value) const {
    if (handle.valid()) {
        const uint32_t v = value ? 1U : 0U;
        writeUBO(uboBlocks[static_cast<size_t>(handle.block)], handle.offset,
                 &v, sizeof(v));
    }
}

void Shader::setInteger(const UniformHandle handle, const int value) const {
    if (handle.valid()) {
        writeUBO(uboBlocks[static_cast<size_t>(handle.block)], handle.offset,
                 &value, sizeof(value));
    }
}

void Shader::setFloat(const UniformHandle handle, const float value) const {
    if (handle.valid()) {
        writeUBO(uboBlocks[static_cast<size_t>(handle.block)], handle.offset,
                 &value, sizeof(value));
    }
}

void Shader::setFloat2(const UniformHandle handle,
                       const glm::vec2&    value) const {
    if (handle.valid()) {
        writeUBO(uboBlocks[static_cast<size_t>(handle.block)], handle.offset,
                 glm::value_ptr(value), sizeof(value));
    }
}

void Shader::setFloat3(const UniformHandle handle,
                       const glm::vec3&    value) const {
    if (handle.valid()) {
        writeUBO(uboBlocks[static_cast<size_t>(handle.block)], handle.offset,
                 glm::value_ptr(value), sizeof(float) * 3);
    }
}

void Shader::setFloat4(const UniformHandle handle,
                       const glm::vec4&    value) const {
    if (handle.valid()) {
        writeUBO(uboBlocks[static_cast<size_t>(handle.block)], handle.offset,
                 glm::value_ptr(value), sizeof(value));
    }
}

void Shader::setMat4(const UniformHandle handle, const glm::mat4& value) const {
    if (handle.valid()) {
        writeUBO(uboBlocks[static_cast<size_t>(handle.block)], handle.offset,
                 glm::value_ptr(value), sizeof(value));
    }
}

}  // namespace sponge::gpu
