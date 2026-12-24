#pragma once

#include "gpumemory.hpp"
#include "shadermodules.hpp"

#include <vector>

namespace skeleton {

// Draws the `quad` shaders into an offscreen image with a pipeline built only
// from reflection, reads the image back and checks the pixels, including the
// row order. Returns false and logs on the first failure.
bool checkPipeline(VkDevice device, GpuMemory& memory,
                   const std::vector<ShaderModule>& shaders,
                   VkPipelineCache                  cache);

}  // namespace skeleton
