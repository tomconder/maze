#pragma once

#include "gpumemory.hpp"
#include "shadermodules.hpp"

#include <vulkan/vulkan.h>

#include <vector>

namespace skeleton {

// Runs the depth prepass into velocity and depth targets, then the temporal
// resolve on them in the same submission, with the depth sampled in its read
// only layout. Checks the history lookup through the velocity target, through
// the camera reprojection, and the rejection of history that leaves the
// screen. Then checks that the present pass shows an offscreen image the right
// way up in both targets. Returns false and logs on a failure.
bool checkTaa(VkDevice device, GpuMemory& memory,
              const std::vector<ShaderModule>& shaders, VkPipelineCache cache);

}  // namespace skeleton
