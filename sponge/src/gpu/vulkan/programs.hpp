#pragma once

// The Vulkan side of gpu::Shader: the stages that make one program. Only
// gpu/vulkan includes this header.

#include "gpu/vulkan/shadermodules.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace sponge::gpu::vulkan {

struct Program {
    std::string               name;
    std::vector<const Stage*> stages;
};

// Returns an id above 0.
uint32_t createProgram(Program program);
bool     findProgram(uint32_t id, Program& out);
void     destroyProgram(uint32_t id);

}  // namespace sponge::gpu::vulkan
