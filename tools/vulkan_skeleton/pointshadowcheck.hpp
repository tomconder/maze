#pragma once

#include "gpumemory.hpp"
#include "shadermodules.hpp"

#include <vulkan/vulkan.h>

#include <vector>

namespace skeleton {

// Draws a wall and a smaller occluder into the -z face of the second cube of an
// R16F cube array with the point shadow stages, reads the distances back, then
// lights the `pbr` sample with one point light in slot 1 and the array as its
// point shadow map. The surface under the occluder must be dark, the rest must
// be as bright as without shadows. Returns false and logs on a failure.
bool checkPointShadows(VkDevice device, GpuMemory& memory,
                       const std::vector<ShaderModule>& shaders,
                       VkPipelineCache                  cache);

}  // namespace skeleton
