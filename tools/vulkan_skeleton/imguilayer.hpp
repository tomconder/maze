#pragma once

#include <vulkan/vulkan.h>

struct GLFWwindow;

namespace skeleton {

// The ImGui Vulkan backend on dynamic rendering. ImGui draws with its own
// viewport and the Vulkan convention (row 0 is the top of the display), so it
// is drawn into the swapchain pass as it is, without the negative viewport of
// the scene. A layer made with a window also takes its input from GLFW. A layer
// without one is headless: the caller gives the display size each frame.
class ImGuiLayer {
public:
    ImGuiLayer(GLFWwindow* window, VkInstance instance,
               VkPhysicalDevice physical, VkDevice device, uint32_t queueFamily,
               VkQueue queue, VkFormat colorFormat, uint32_t imageCount,
               VkPipelineCache cache);
    ~ImGuiLayer();
    ImGuiLayer(const ImGuiLayer&)            = delete;
    ImGuiLayer& operator=(const ImGuiLayer&) = delete;

    // Starts a frame. ImGui calls are valid until record().
    void newFrame(VkExtent2D displaySize);

    // Ends the frame and draws it. Call inside a rendering scope of the format
    // the layer was made for.
    void record(VkCommandBuffer commandBuffer);

private:
    bool hasWindow_;
};

}  // namespace skeleton
