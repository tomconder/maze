#pragma once

#include "gpumemory.hpp"

#include <vulkan/vulkan.h>

namespace skeleton {

// Draws a filled rectangle and a line of text with the ImGui Vulkan backend
// into an offscreen target, in two frames, and reads the target back. The
// rectangle must have its colour, the text must leave pixels, and the top of
// the display must be the first row of the image. Returns false and logs on a
// failure.
bool checkImGui(VkInstance instance, VkPhysicalDevice physical, VkDevice device,
                GpuMemory& memory, VkPipelineCache cache);

}  // namespace skeleton
