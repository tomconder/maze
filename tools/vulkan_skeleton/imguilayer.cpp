#include "imguilayer.hpp"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>

namespace skeleton {

namespace {

// ImGui makes its own descriptor pool for the font and any user texture.
constexpr uint32_t descriptorPoolSize = 16;
constexpr uint32_t minImageCount      = 2;
constexpr float    headlessDelta      = 1.F / 60.F;
// The backend makes many small buffers. The size stops the validation layer
// from warning about a dedicated allocation for each.
constexpr VkDeviceSize minAllocation = 1024 * 1024;

}  // namespace

ImGuiLayer::ImGuiLayer(GLFWwindow* window, VkInstance instance,
                       VkPhysicalDevice physical, VkDevice device,
                       uint32_t queueFamily, VkQueue queue,
                       VkFormat colorFormat, uint32_t imageCount,
                       VkPipelineCache cache) :
    hasWindow_(window != nullptr) {
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    if (hasWindow_) {
        ImGui_ImplGlfw_InitForVulkan(window, true);
    }

    VkPipelineRenderingCreateInfo rendering{
        VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO
    };
    rendering.colorAttachmentCount    = 1;
    rendering.pColorAttachmentFormats = &colorFormat;

    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion                                   = VK_API_VERSION_1_3;
    info.Instance                                     = instance;
    info.PhysicalDevice                               = physical;
    info.Device                                       = device;
    info.QueueFamily                                  = queueFamily;
    info.Queue                                        = queue;
    info.DescriptorPoolSize                           = descriptorPoolSize;
    info.MinImageCount                                = minImageCount;
    info.ImageCount                                   = imageCount;
    info.PipelineCache                                = cache;
    info.MinAllocationSize                            = minAllocation;
    info.UseDynamicRendering                          = true;
    info.PipelineInfoMain.PipelineRenderingCreateInfo = rendering;
    ImGui_ImplVulkan_Init(&info);
}

ImGuiLayer::~ImGuiLayer() {
    ImGui_ImplVulkan_Shutdown();
    if (hasWindow_) {
        ImGui_ImplGlfw_Shutdown();
    }
    ImGui::DestroyContext();
}

void ImGuiLayer::newFrame(VkExtent2D displaySize) {
    ImGui_ImplVulkan_NewFrame();
    if (hasWindow_) {
        ImGui_ImplGlfw_NewFrame();
    } else {
        ImGuiIO& io    = ImGui::GetIO();
        io.DisplaySize = { static_cast<float>(displaySize.width),
                           static_cast<float>(displaySize.height) };
        io.DeltaTime   = headlessDelta;
    }
    ImGui::NewFrame();
}

void ImGuiLayer::record(VkCommandBuffer commandBuffer) {
    ImGui::Render();
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), commandBuffer);
}

}  // namespace skeleton
