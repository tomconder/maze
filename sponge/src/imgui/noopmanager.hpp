#pragma once

struct GLFWwindow;

namespace sponge::imgui {

class NoopManager final {
public:
    void onAttach(GLFWwindow*) {}

    void onDetach() { /* nothing */ }

    bool isEventHandled() const {
        return false;
    }

    void begin() { /* nothing */ }

    void end() { /* nothing */ }
};
}  // namespace sponge::imgui
