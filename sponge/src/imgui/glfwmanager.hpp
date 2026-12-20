#pragma once

struct GLFWwindow;

namespace sponge::imgui {

class GLFWManager final {
public:
    void onAttach(GLFWwindow* window);
    void onDetach();
    bool isEventHandled() const;
    void begin();
    void end();
};
}  // namespace sponge::imgui
