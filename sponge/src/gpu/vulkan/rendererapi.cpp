#include "gpu/rendererapi.hpp"

#include "gpu/vulkan/vulkan.hpp"

namespace sponge::gpu {

void RendererAPI::init() const {}

void RendererAPI::setClearColor(const glm::vec4& color) const {
    vulkan::state().clearColor = { color.r, color.g, color.b, color.a };
}

// The swapchain is cleared when the frame is recorded.
void RendererAPI::clear(bool) const {}

}  // namespace sponge::gpu
