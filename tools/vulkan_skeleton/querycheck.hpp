#pragma once

#include "gpumemory.hpp"
#include "shadermodules.hpp"

#include <vulkan/vulkan.h>

#include <vector>

namespace skeleton {

// Timestamp queries: the time between two timestamps of an empty pass and of a
// pass with thousands of draws, read without waiting once the submission has
// finished. Occlusion queries: proxy rectangles drawn after a wall with a depth
// test only and no colour writes. A proxy behind the wall, and one outside the
// screen, count 0 samples. The others count more than 0. Returns false and logs
// on a failure.
bool checkQueries(VkDevice device, GpuMemory& memory,
                  const std::vector<ShaderModule>& shaders,
                  VkPipelineCache                  cache);

}  // namespace skeleton
