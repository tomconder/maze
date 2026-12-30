#pragma once

#include "gpu/barrier.hpp"
#include "gpu/transparentstringhash.hpp"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace sponge::gpu {

struct ShaderCreateInfo {
    std::string name;
    std::string vertexShader   = "";
    std::string fragmentShader = "";
    std::string geometryShader = "";
    std::string computeShader  = "";
};

class Shader final {
public:
    explicit Shader(const ShaderCreateInfo& createInfo);
    ~Shader();

    void bind() const;
    void unbind() const;

    // Dispatch groupsX * groupsY * groupsZ work groups (compute shaders only).
    // writes is what the shader writes. The caller must call gpu::barrier()
    // with it before the next shader is bound; a Debug build asserts that.
    void dispatch(Barrier writes, uint32_t groupsX, uint32_t groupsY = 1,
                  uint32_t groupsZ = 1) const;

    // A setter names a uniform block member. A texture is not one: bind it with
    // bindTexture() to the unit of its [[vk::binding]].
    // The setters need no bound program. A value in a uniform block is
    // staged and uploaded at the next bind(), or at once if already bound.
    // Between beginBatch() and endBatch() a bound shader holds the upload, so
    // a run of setters before one draw costs one upload, not one per setter.
    // Nothing may draw with this shader inside the pair.
    void beginBatch() const {
        batching = true;
    }
    void endBatch() const;

    // A uniform block member found by name once. The handle overloads below
    // skip the name lookup that each by-name setter repeats, for a uniform set
    // on every draw. A handle only fits the shader that made it.
    struct UniformHandle {
        int32_t block  = -1;
        int32_t offset = 0;

        bool valid() const {
            return block >= 0;
        }
    };
    // Logs a warning and returns an invalid handle if no block has the name.
    // A setter given an invalid handle does nothing.
    UniformHandle findUniform(std::string_view name) const;
    void          setBoolean(UniformHandle handle, bool value) const;
    void          setInteger(UniformHandle handle, int value) const;
    void          setFloat(UniformHandle handle, float value) const;
    void          setFloat2(UniformHandle handle, const glm::vec2& value) const;
    void          setFloat3(UniformHandle handle, const glm::vec3& value) const;
    void          setFloat4(UniformHandle handle, const glm::vec4& value) const;
    void          setMat4(UniformHandle handle, const glm::mat4& value) const;

    void setBoolean(std::string_view name, bool value) const;
    void setFloat(std::string_view name, float value) const;
    void setFloat2(std::string_view name, const glm::vec2& value) const;
    void setFloat3(std::string_view name, const glm::vec3& value) const;
    void setFloat4(std::string_view name, const glm::vec4& value) const;
    void setInteger(std::string_view name, int value) const;
    void setMat4(std::string_view name, const glm::mat4& value) const;
    // Writes the first values.size() elements of a mat4 array. A block lists
    // an array only as "name[0]", so a single setMat4("name[1]") finds nothing.
    void setMat4Array(std::string_view           name,
                      std::span<const glm::mat4> values) const;

    uint32_t getId() const {
        return program;
    }

    const std::string& getName() const {
        return shaderName;
    }

private:
    // Names a setter asked for that no block has. Each is logged once.
    mutable std::unordered_set<std::string, TransparentStringHash,
                               std::equal_to<>>
        missingUniforms;

    uint32_t    compileShader(uint32_t type, const std::string& source) const;
    uint32_t    compileStage(uint32_t type, std::string_view stageName,
                             const std::string& name) const;
    uint32_t    linkProgram(std::span<const uint32_t> stages) const;
    uint32_t    program = 0;
    std::string shaderName;

    // UBO support for Slang-generated shaders
    struct UBOBlock {
        uint32_t buffer  = 0;
        uint32_t binding = 0;
        int32_t  size    = 0;
        std::unordered_map<std::string, int32_t, TransparentStringHash,
                           std::equal_to<>>
                                     offsets;
        mutable std::vector<uint8_t> staging;
        mutable bool                 dirty = false;
    };
    std::vector<UBOBlock> uboBlocks;
    mutable bool          isBound  = false;
    mutable bool          batching = false;

    void unbindFromDraws() const;
    void initUBO();
    void uploadUBO() const;
    void writeUBO(const UBOBlock& block, int32_t offset, const void* data,
                  size_t bytes) const;
    void setInUBO(std::string_view name, const void* data, size_t bytes) const;
};
}  // namespace sponge::gpu
