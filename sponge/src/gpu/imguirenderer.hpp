#pragma once

struct GLFWwindow;
struct ImDrawData;

namespace sponge::gpu {

// The part of the ImGui backend that depends on the GPU API: the platform
// binding for the window and the renderer. The ImGui context belongs to the
// caller.
void initImGuiRenderer(GLFWwindow* window);
// Ends the GPU work first, then frees the backend.
void shutdownImGuiRenderer();
void newImGuiRendererFrame();
// Draws into the window. Call after the last pass of the frame.
void renderImGuiDrawData(ImDrawData* drawData);

}  // namespace sponge::gpu
