#pragma once

#include "gpumemory.hpp"
#include "shadermodules.hpp"

#include <vulkan/vulkan.h>

#include <vector>

namespace skeleton {

// Draws shadow casters into two layers of an RGBA32F moment array with the
// shadow shaders, reads the moments back, then lights the `pbr` sample with the
// array as its shadow map and checks that the surface under the caster is dark
// and the rest is lit. Returns false and logs on the first failure.
bool checkShadows(VkDevice device, GpuMemory& memory,
                  const std::vector<ShaderModule>& shaders,
                  VkPipelineCache                  cache);

}  // namespace skeleton
