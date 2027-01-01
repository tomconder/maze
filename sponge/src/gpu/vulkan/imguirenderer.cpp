#include "gpu/imguirenderer.hpp"

#include "gpu/vulkan/vulkan.hpp"

#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>

namespace sponge::gpu {

namespace {

// ImGui makes its own descriptor pool for the font and any user texture.
constexpr uint32_t descriptorPoolSize = 16;
constexpr uint32_t minImageCount      = 2;
// The backend makes many small buffers. The size stops the validation layer
// from warning about a dedicated allocation for each.
constexpr VkDeviceSize minAllocation = 1024 * 1024;

}  // namespace

void initImGuiRenderer(GLFWwindow* window) {
    auto& s = vulkan::state();
    ImGui_ImplGlfw_InitForVulkan(window, true);

    // ImGui draws into the swapchain image, so it is made for that format.
    VkFormat                      colorFormat = s.swapchain.handle.image_format;
    VkPipelineRenderingCreateInfo rendering{
        VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO
    };
    rendering.colorAttachmentCount    = 1;
    rendering.pColorAttachmentFormats = &colorFormat;

    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = vulkan::apiVersion;
    info.Instance   = s.instance.instance;
    info.PhysicalDevice =
        static_cast<VkPhysicalDevice>(s.device.physical_device.physical_device);
    info.Device              = s.device.device;
    info.QueueFamily         = s.queueFamily;
    info.Queue               = s.queue;
    info.DescriptorPoolSize  = descriptorPoolSize;
    info.MinImageCount       = minImageCount;
    info.ImageCount          = static_cast<uint32_t>(s.swapchain.images.size());
    info.MinAllocationSize   = minAllocation;
    info.UseDynamicRendering = true;
    info.PipelineInfoMain.PipelineRenderingCreateInfo = rendering;
    ImGui_ImplVulkan_Init(&info);
}

void shutdownImGuiRenderer() {
    vkDeviceWaitIdle(vulkan::state().device.device);
    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplGlfw_Shutdown();
}

void newImGuiRendererFrame() {
    ImGui_ImplVulkan_NewFrame();
}

// ImGui draws with its own viewport and the Vulkan convention (row 0 is the
// top of the display), so it goes into the swapchain pass as it is, without
// the negative viewport of the scene.
void renderImGuiDrawData(ImDrawData* drawData) {
    auto& s = vulkan::state();
    if (s.pass.commands != VK_NULL_HANDLE && s.pass.framebuffer != 0) {
        return;
    }
    if (s.pass.commands == VK_NULL_HANDLE &&
        !vulkan::beginBackbufferRendering(nullptr)) {
        return;
    }
    ImGui_ImplVulkan_RenderDrawData(drawData, s.pass.commands);
    s.descriptorEpoch++;
}

}  // namespace sponge::gpu
