#include "gpu/shader.hpp"

#include "debug/profiler.hpp"
#include "gpu/gl/gl.hpp"
#include "gpu/shaderutils.hpp"
#include "logging/log.hpp"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

namespace sponge::gpu {

// shader.hpp spells these types without glad.
static_assert(std::is_same_v<int32_t, GLint>);
static_assert(std::is_same_v<int32_t, GLsizei>);
static_assert(std::is_same_v<uint32_t, GLenum>);

Shader::Shader(const ShaderCreateInfo& createInfo) {
    assert(!createInfo.name.empty());

    shaderName = createInfo.name;

    std::vector<uint32_t> stages;
    if (!createInfo.computeShader.empty()) {
        stages.push_back(compileStage(GL_COMPUTE_SHADER, "compute",
                                      createInfo.computeShader));
    } else {
        assert(!createInfo.vertexShader.empty());
        assert(!createInfo.fragmentShader.empty());

        stages.push_back(
            compileStage(GL_VERTEX_SHADER, "vertex", createInfo.vertexShader));
        stages.push_back(compileStage(GL_FRAGMENT_SHADER, "fragment",
                                      createInfo.fragmentShader));
        if (!createInfo.geometryShader.empty()) {
            stages.push_back(compileStage(GL_GEOMETRY_SHADER, "geometry",
                                          createInfo.geometryShader));
        }
    }

    // A stage id of 0 means its compile already logged the error; don't link
    // a partial program and limp on with glUseProgram(0) rendering nothing
    // for the rest of the run.
    program =
        std::ranges::find(stages, 0U) == stages.end() ? linkProgram(stages) : 0;
    if (program == 0) {
        SPONGE_GL_CRITICAL("Shader '{}' failed to build; aborting", shaderName);
        std::exit(EXIT_FAILURE);
    }

    initUBO();

    for (const auto stage : stages) {
        glDetachShader(program, stage);
        glDeleteShader(stage);
    }
}

Shader::~Shader() {
    for (const auto& block : uboBlocks) {
        glDeleteBuffers(1, &block.buffer);
    }
    glDeleteProgram(program);
}

void Shader::bind() const {
    SPONGE_PROFILE_SECTION("Shader::bind");
    glUseProgram(program);
    for (const auto& block : uboBlocks) {
        glBindBufferBase(GL_UNIFORM_BUFFER, block.binding, block.buffer);
    }
    isBound = true;
    uploadUBO();
}

void Shader::endBatch() const {
    batching = false;
    if (isBound) {
        uploadUBO();
    }
}

void Shader::unbind() const {
    isBound = false;
    glUseProgram(0);
}

void Shader::dispatch(const uint32_t groupsX, const uint32_t groupsY,
                      const uint32_t groupsZ) const {
    assert(program != 0);
    bind();
    glDispatchCompute(groupsX, groupsY, groupsZ);
    unbind();
}

void Shader::setBoolean(const std::string_view name, const bool value) const {
    uint32_t v = value ? 1u : 0u;
    if (!trySetInUBO(name, &v, sizeof(v))) {
        glProgramUniform1ui(program, getUniformLocation(name), v);
    }
}

void Shader::setFloat(const std::string_view name, const float value) const {
    if (!trySetInUBO(name, &value, sizeof(value))) {
        glProgramUniform1f(program, getUniformLocation(name), value);
    }
}

void Shader::setFloat2(const std::string_view name,
                       const glm::vec2&       value) const {
    if (!trySetInUBO(name, glm::value_ptr(value), sizeof(value))) {
        glProgramUniform2f(program, getUniformLocation(name), value.x, value.y);
    }
}

void Shader::setFloat3(const std::string_view name,
                       const glm::vec3&       value) const {
    if (!trySetInUBO(name, glm::value_ptr(value), sizeof(float) * 3)) {
        glProgramUniform3f(program, getUniformLocation(name), value.x, value.y,
                           value.z);
    }
}

void Shader::setFloat4(const std::string_view name,
                       const glm::vec4&       value) const {
    if (!trySetInUBO(name, glm::value_ptr(value), sizeof(value))) {
        glProgramUniform4f(program, getUniformLocation(name), value.x, value.y,
                           value.z, value.a);
    }
}

void Shader::setInteger(const std::string_view name, const int value) const {
    if (!trySetInUBO(name, &value, sizeof(value))) {
        glProgramUniform1i(program, getUniformLocation(name), value);
    }
}

void Shader::setMat4(const std::string_view name,
                     const glm::mat4&       value) const {
    if (!trySetInUBO(name, glm::value_ptr(value), sizeof(value))) {
        glProgramUniformMatrix4fv(program, getUniformLocation(name), 1,
                                  GL_FALSE, value_ptr(value));
    }
}

void Shader::setMat4Array(const std::string_view           name,
                          const std::span<const glm::mat4> values) const {
    const auto first = std::string(name) + "[0]";
    if (!trySetInUBO(first, values.data(), values.size_bytes())) {
        glProgramUniformMatrix4fv(program, getUniformLocation(name),
                                  static_cast<GLsizei>(values.size()), GL_FALSE,
                                  glm::value_ptr(values[0]));
    }
}

uint32_t Shader::compileShader(const GLenum       type,
                               const std::string& source) const {
    const uint32_t id = glCreateShader(type);
    assert(id != 0);

    const char* srcPtr = source.c_str();
    glShaderSource(id, 1, &srcPtr, nullptr);
    glCompileShader(id);

    int32_t result = GL_FALSE;
    glGetShaderiv(id, GL_COMPILE_STATUS, &result);
    if (result == GL_FALSE) {
        int length = 0;
        glGetShaderiv(id, GL_INFO_LOG_LENGTH, &length);
        if (length > 0) {
            std::vector<GLchar> message(length);
            glGetShaderInfoLog(id, length, &length, message.data());
            SPONGE_GL_ERROR("Shader compiling failed: {0}", message.data());
        }
        glDeleteShader(id);
        return 0;
    }

    return id;
}

uint32_t Shader::compileStage(const GLenum                      type,
                              [[maybe_unused]] std::string_view stageName,
                              const std::string&                name) const {
    SPONGE_GL_INFO("Loading {} shader: [{}, {}]", stageName, shaderName, name);
    const std::string source = loadGlslSource(name);
    assert(!source.empty());
    return compileShader(type, source);
}

uint32_t Shader::linkProgram(const std::span<const uint32_t> stages) const {
    const uint32_t id = glCreateProgram();
    labelObject(GL_PROGRAM, id, shaderName);

    for (const auto stage : stages) {
        glAttachShader(id, stage);
    }

    glLinkProgram(id);

    int32_t result = GL_FALSE;

    glGetProgramiv(id, GL_LINK_STATUS, &result);
    if (result == GL_FALSE) {
        int length = 0;
        glGetProgramiv(id, GL_INFO_LOG_LENGTH, &length);
        if (length > 0) {
            std::vector<GLchar> message(length);
            glGetProgramInfoLog(id, length, &length, message.data());
            SPONGE_GL_ERROR("Shader linking failed: {0}", message.data());
        }
        glDeleteProgram(id);
        return 0;
    }

    glValidateProgram(id);

    return id;
}

GLint Shader::getUniformLocation(const std::string_view name) const {
    SPONGE_PROFILE_SECTION("Shader::getUniformLocation");
    assert(!name.empty());

    if (const auto it = uniformLocations.find(name);
        it != uniformLocations.end()) {
        return it->second;
    }

    // allocate string if not cached
    std::string nameStr(name);
    const auto  location = glGetUniformLocation(program, nameStr.c_str());
    if (location == -1) {
        SPONGE_GL_WARN("Uniform name not found: [{}, {}]", nameStr.c_str(),
                       program);
    }
    uniformLocations.emplace(std::move(nameStr), location);

    return location;
}

namespace {

// Maps a driver uniform name to the name the shader code uses.
std::string normalizeUniformName(std::string name) {
    // Strip Slang's _N disambiguation suffixes from mangled names
    // e.g. "directionalLight_0.color_0"  -> "directionalLight.color"
    //      "pointLights_0[0].color_1"    -> "pointLights[0].color"
    for (size_t pos = 0; pos + 2 < name.size();) {
        if (name[pos] == '_' && std::isdigit(name[pos + 1]) &&
            (name[pos + 2] == '.' || name[pos + 2] == '[')) {
            name.erase(pos, 2);
        } else {
            ++pos;
        }
    }
    if (name.size() > 2 && name[name.size() - 2] == '_' &&
        std::isdigit(name[name.size() - 1])) {
        name.erase(name.size() - 2);
    }
    // Strip the block instance-name prefix that OpenGL prepends when the
    // interface block has an instance name (e.g. "params.mvp" -> "mvp",
    // "params.directionalLight.color" -> "directionalLight.color").
    if (const auto dot = name.find('.'); dot != std::string::npos) {
        name.erase(0, dot + 1);
    }
    return name;
}

}  // namespace

void Shader::initUBO() {
    int32_t numBlocks = 0;
    glGetProgramiv(program, GL_ACTIVE_UNIFORM_BLOCKS, &numBlocks);
    if (numBlocks == 0) {
        return;
    }

    uboBlocks.resize(static_cast<size_t>(numBlocks));
    for (int32_t b = 0; b < numBlocks; ++b) {
        const auto blockIdx = static_cast<GLuint>(b);
        glUniformBlockBinding(program, blockIdx, blockIdx);

        int32_t blockSize = 0;
        glGetActiveUniformBlockiv(program, blockIdx, GL_UNIFORM_BLOCK_DATA_SIZE,
                                  &blockSize);

        UBOBlock& block = uboBlocks[static_cast<size_t>(b)];
        block.binding   = static_cast<uint32_t>(b);
        block.size      = blockSize;

        glCreateBuffers(1, &block.buffer);
        glNamedBufferStorage(block.buffer, blockSize, nullptr,
                             GL_DYNAMIC_STORAGE_BIT);
        glBindBufferBase(GL_UNIFORM_BUFFER, block.binding, block.buffer);

        block.staging.assign(static_cast<size_t>(blockSize), 0);
    }

    int32_t numUniforms = 0;
    glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &numUniforms);

    for (int32_t i = 0; i < numUniforms; ++i) {
        const auto ui         = static_cast<GLuint>(i);
        int32_t    blockIndex = -1;
        glGetActiveUniformsiv(program, 1, &ui, GL_UNIFORM_BLOCK_INDEX,
                              &blockIndex);
        if (blockIndex < 0 || blockIndex >= numBlocks) {
            continue;
        }

        int32_t offset = 0;
        glGetActiveUniformsiv(program, 1, &ui, GL_UNIFORM_OFFSET, &offset);

        std::array<char, 256> rawName = {};
        GLsizei               nameLen = 0;
        glGetActiveUniformName(program, ui,
                               static_cast<GLsizei>(rawName.size()), &nameLen,
                               rawName.data());

        const std::string name = normalizeUniformName(
            std::string(rawName.data(), static_cast<size_t>(nameLen)));
        uboBlocks[static_cast<size_t>(blockIndex)].offsets[name] = offset;
        SPONGE_GL_DEBUG("UBO block[{}] member: [{}] offset={}", blockIndex,
                        name, offset);
    }
}

void Shader::uploadUBO() const {
    SPONGE_PROFILE_SECTION("Shader::uploadUBO");
    for (const auto& block : uboBlocks) {
        if (!block.dirty) {
            continue;
        }
        glNamedBufferSubData(block.buffer, 0, block.size, block.staging.data());
        block.dirty = false;
    }
}

void Shader::writeUBO(const UBOBlock& block, const GLint offset,
                      const void* data, const size_t bytes) const {
    assert(static_cast<size_t>(offset) + bytes <= block.staging.size());
    std::memcpy(block.staging.data() + offset, data, bytes);
    block.dirty = true;
    if (isBound && !batching) {
        uploadUBO();
    }
}

bool Shader::trySetInUBO(std::string_view name, const void* data,
                         size_t bytes) const {
    SPONGE_PROFILE_SECTION("Shader::trySetInUBO");
    for (const auto& block : uboBlocks) {
        auto it = block.offsets.find(name);
        if (it == block.offsets.end()) {
            continue;
        }
        writeUBO(block, it->second, data, bytes);
        return true;
    }
    return false;
}

Shader::UniformHandle Shader::findUniform(const std::string_view name) const {
    for (size_t i = 0; i < uboBlocks.size(); i++) {
        if (const auto it = uboBlocks[i].offsets.find(name);
            it != uboBlocks[i].offsets.end()) {
            return { static_cast<int32_t>(i), it->second };
        }
    }
    SPONGE_GL_WARN("Uniform block member not found: [{}, {}]", name, program);
    return {};
}

void Shader::setBoolean(const UniformHandle handle, const bool value) const {
    if (handle.valid()) {
        const uint32_t v = value ? 1u : 0u;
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
