// sponge/src/platform/glfw/core/inputmanager.hpp
#pragma once
#include "input/actionmap.hpp"
#include "input/devicestate.hpp"
#include "input/gameaction.hpp"
#include "input/inputcontext.hpp"
#include "input/inputsnapshot.hpp"

#include <GLFW/glfw3.h>

#include <atomic>
#include <string>

namespace sponge::platform::glfw::core {

class InputManager {
public:
    void onAttach(GLFWwindow* glfwWindow);
    void onDetach();
    void recenterCursor();
    void update();
    void onMouseWarped();

    const input::InputSnapshot& getSnapshot() const {
        return snapshot;
    }

    void consumeActive(const input::GameAction a) {
        snapshot.active[+a] = false;
    }

    void setActiveContext(const input::InputContext ctx) {
        actionMap.setActiveContext(ctx);
    }

    // Primary keyboard binding for an action, or 0 when it has none.
    int getPrimaryKey(const input::GameAction action) const {
        return actionMap.getPrimaryKey(action);
    }

    // Display name for a raw key code, e.g. "W", "Escape", "Unbound".
    static std::string keyLabel(int rawCode);

    // The next key pressed replaces the primary keyboard binding of action;
    // see ActionMap::requestRebind().
    void requestRebind(const input::GameAction action) {
        actionMap.requestRebind(action);
    }

    bool isRebinding() const {
        return actionMap.isRebinding();
    }

    // Drops every stored key override; applied on the main thread in update().
    void requestResetBindings() {
        actionMap.requestResetBindings();
    }

    // Enable continuous cursor recentering while mouse-look is active.
    // Prevents the cursor from drifting outside the window and sending
    // negative coordinates to ImGui.
    void setMouseLookActive(const bool active) {
        mouseLookActive.store(active, std::memory_order_release);
    }

private:
    GLFWwindow* window = nullptr;

    // Written from the update thread (MazeLayer), read from the main thread
    // (recenterCursor/update).
    std::atomic<bool> mouseLookActive{ false };

    input::InputSnapshot snapshot;
    input::ActionMap     actionMap;

    // Polled state — main thread only
    input::DeviceState state;

    double prevCursorX = 0.0;
    double prevCursorY = 0.0;

    void pollGamepad();
    void clearGamepad();

    // Static joystick callback for hot-plug; uses instance pointer
    static InputManager* instance;
    static void          joystickCallback(int jid, int event);
};

}  // namespace sponge::platform::glfw::core
