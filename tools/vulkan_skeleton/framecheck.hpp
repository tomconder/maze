#pragma once

#include "gpumemory.hpp"
#include "shadermodules.hpp"

#include <vulkan/vulkan.h>

#include <vector>

namespace skeleton {

// Renders a quad whose colour changes every frame into an offscreen image per
// frame in flight, through one DrawScene with a uniform slice per frame. Two
// tests: both frames are prepared before either runs (a slice shared between
// frames shows as the wrong colour), then a pipelined loop that waits on the
// fence of a slot before it reuses it. Every frame is read back and compared.
// Returns false and logs on a failure.
bool checkFrames(VkDevice device, GpuMemory& memory,
                 const std::vector<ShaderModule>& shaders,
                 VkPipelineCache                  cache);

}  // namespace skeleton
