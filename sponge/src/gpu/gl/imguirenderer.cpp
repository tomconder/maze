#include "gpu/imguirenderer.hpp"

#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

namespace sponge::gpu {

void initImGuiRenderer(GLFWwindow* window) {
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init();
}

void shutdownImGuiRenderer() {
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
}

void newImGuiRendererFrame() {
    ImGui_ImplOpenGL3_NewFrame();
}

void renderImGuiDrawData(ImDrawData* drawData) {
    ImGui_ImplOpenGL3_RenderDrawData(drawData);
}

}  // namespace sponge::gpu
