#pragma once

#include "gpumemory.hpp"
#include "shadermodules.hpp"

#include <vulkan/vulkan.h>

#include <vector>

namespace skeleton {

// Checks the formats the GL renderer uses against the device, and draws into
// the HDR targets and samples the compressed textures. A format the game needs
// and the device lacks makes this return false. A format with a known
// replacement (RGB16F to RGBA16F, RGB8 to RGBA8, D24 to D32F) is only logged.
bool checkFormats(VkPhysicalDevice physical, VkDevice device, GpuMemory& memory,
                  const std::vector<ShaderModule>& shaders,
                  VkPipelineCache                  cache);

}  // namespace skeleton
