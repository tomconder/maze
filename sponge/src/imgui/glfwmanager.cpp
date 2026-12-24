#include "imgui/glfwmanager.hpp"

#include "gpu/imguirenderer.hpp"

#include <GLFW/glfw3.h>

#include <imgui.h>
#include <imgui_impl_glfw.h>

namespace sponge::imgui {

void GLFWManager::onAttach(GLFWwindow* window) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;

    io.IniFilename = nullptr;

    gpu::initImGuiRenderer(window);
}

void GLFWManager::onDetach() {
    gpu::shutdownImGuiRenderer();
    ImGui::DestroyContext();
}

bool GLFWManager::isEventHandled() const {
    const auto& io = ImGui::GetIO();
    return io.WantCaptureMouse || io.WantCaptureKeyboard;
}

void GLFWManager::begin() {
    gpu::newImGuiRendererFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
}

void GLFWManager::end() {
    ImGui::Render();
    gpu::renderImGuiDrawData(ImGui::GetDrawData());
}

}  // namespace sponge::imgui
