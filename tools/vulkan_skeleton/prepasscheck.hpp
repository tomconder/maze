#pragma once

#include "gpumemory.hpp"
#include "shadermodules.hpp"

#include <vulkan/vulkan.h>

#include <vector>

namespace skeleton {

// Runs the depth prepass shaders into a velocity, a normal and a depth target
// and checks the values read back: the mesh quad, its back face, the masked
// variant (the transparent half must write nothing) and two instanced cubes
// (each must read its own instance). Returns false and logs on a failure.
bool checkPrepass(VkDevice device, GpuMemory& memory,
                  const std::vector<ShaderModule>& shaders,
                  VkPipelineCache                  cache);

}  // namespace skeleton
