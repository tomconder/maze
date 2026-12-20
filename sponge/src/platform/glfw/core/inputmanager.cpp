#include "platform/glfw/core/inputmanager.hpp"

#include <cctype>
#include <string>

#include "input/devicestate.hpp"
#include "input/gamepadcode.hpp"
#include "input/keycode.hpp"

namespace sponge::platform::glfw::core {

// The input codes carry GLFW's values, so the raw state indexes by them.
static_assert(input::keyCount == GLFW_KEY_LAST + 1);
static_assert(input::mouseButtonCount == GLFW_MOUSE_BUTTON_LAST + 1);
static_assert(+input::GamepadButton::Count == GLFW_GAMEPAD_BUTTON_LAST + 1);
static_assert(+input::GamepadButton::DpadLeft == GLFW_GAMEPAD_BUTTON_DPAD_LEFT);
static_assert(+input::GamepadAxis::Count == GLFW_GAMEPAD_AXIS_LAST + 1);
static_assert(+input::GamepadAxis::RightTrigger ==
              GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER);

InputManager* InputManager::instance = nullptr;

void InputManager::onAttach(GLFWwindow* glfwWindow) {
    window = glfwWindow;

    // Scan for already-connected gamepad
    for (int jid = GLFW_JOYSTICK_1; jid <= GLFW_JOYSTICK_LAST; jid++) {
        if (glfwJoystickIsGamepad(jid)) {
            snapshot.gamepadSlot      = jid;
            snapshot.gamepadConnected = true;
            break;
        }
    }

    // Seed cursor position so first frame has zero delta
    glfwGetCursorPos(window, &prevCursorX, &prevCursorY);

    // Install joystick hot-plug callback
    instance = this;
    glfwSetJoystickCallback(joystickCallback);

    actionMap.buildDefaultBindings();
}

void InputManager::onDetach() {
    glfwSetJoystickCallback(nullptr);
    instance = nullptr;
    window   = nullptr;
}

void InputManager::onMouseWarped() {
    glfwGetCursorPos(window, &prevCursorX, &prevCursorY);
    state.cursorDeltaX = 0.0;
    state.cursorDeltaY = 0.0;
}

void InputManager::recenterCursor() {
    if (!mouseLookActive.load(std::memory_order_acquire)) {
        return;
    }
    int width  = 0;
    int height = 0;
    glfwGetWindowSize(window, &width, &height);
    const double centerX = width / 2.0;
    const double centerY = height / 2.0;
    glfwSetCursorPos(window, centerX, centerY);
    prevCursorX = centerX;
    prevCursorY = centerY;
}

void InputManager::clearGamepad() {
    snapshot.gamepadConnected = false;
    snapshot.gamepadSlot      = -1;
    state.padButtonDown.fill(false);
    state.padAxis.fill(0.f);
}

void InputManager::joystickCallback(const int jid, const int event) {
    if (!instance) {
        return;
    }
    if (event == GLFW_CONNECTED) {
        if (glfwJoystickIsGamepad(jid) && instance->snapshot.gamepadSlot < 0) {
            instance->snapshot.gamepadSlot      = jid;
            instance->snapshot.gamepadConnected = true;
        }
    } else if (event == GLFW_DISCONNECTED) {
        if (jid == instance->snapshot.gamepadSlot) {
            instance->clearGamepad();
        }
    }
}

void InputManager::update() {
    // 1. Copy previous state for edge detection
    state.keyPrev   = state.keyDown;
    state.mousePrev = state.mouseDown;

    // 2. Poll keyboard and mouse button state
    // GLFW has no keys below space; asking for one is an invalid-enum error.
    for (int key = GLFW_KEY_SPACE; key <= GLFW_KEY_LAST; key++) {
        state.keyDown[key] = glfwGetKey(window, key) == GLFW_PRESS;
    }
    for (int button = 0; button <= GLFW_MOUSE_BUTTON_LAST; button++) {
        state.mouseDown[button] =
            glfwGetMouseButton(window, button) == GLFW_PRESS;
    }

    // 3. Poll cursor delta (main thread only)
    double cursorX = 0.0;
    double cursorY = 0.0;
    glfwGetCursorPos(window, &cursorX, &cursorY);
    state.cursorDeltaX = cursorX - prevCursorX;
    state.cursorDeltaY = cursorY - prevCursorY;

    recenterCursor();
    if (!mouseLookActive.load(std::memory_order_acquire)) {
        prevCursorX = cursorX;
        prevCursorY = cursorY;
    }

    // 4. Poll gamepad
    pollGamepad();

    // 5. Map the raw state to actions
    actionMap.resolve(state, snapshot);
}

std::string InputManager::keyLabel(const int rawCode) {
    using input::KeyCode;

    switch (static_cast<KeyCode>(rawCode)) {
        case KeyCode::SpongeKey_None:
            return "Unbound";
        case KeyCode::SpongeKey_Space:
            return "Space";
        case KeyCode::SpongeKey_GraveAccent:
            return "`";
        case KeyCode::SpongeKey_Escape:
            return "Escape";
        case KeyCode::SpongeKey_Enter:
            return "Enter";
        case KeyCode::SpongeKey_Tab:
            return "Tab";
        case KeyCode::SpongeKey_Backspace:
            return "Backspace";
        case KeyCode::SpongeKey_Insert:
            return "Insert";
        case KeyCode::SpongeKey_Delete:
            return "Delete";
        case KeyCode::SpongeKey_Right:
            return "Right";
        case KeyCode::SpongeKey_Left:
            return "Left";
        case KeyCode::SpongeKey_Down:
            return "Down";
        case KeyCode::SpongeKey_Up:
            return "Up";
        case KeyCode::SpongeKey_PageUp:
            return "Page Up";
        case KeyCode::SpongeKey_PageDown:
            return "Page Down";
        case KeyCode::SpongeKey_Home:
            return "Home";
        case KeyCode::SpongeKey_End:
            return "End";
        case KeyCode::SpongeKey_LeftShift:
            return "Left Shift";
        case KeyCode::SpongeKey_RightShift:
            return "Right Shift";
        case KeyCode::SpongeKey_LeftControl:
            return "Left Ctrl";
        case KeyCode::SpongeKey_RightControl:
            return "Right Ctrl";
        case KeyCode::SpongeKey_LeftAlt:
            return "Left Alt";
        case KeyCode::SpongeKey_RightAlt:
            return "Right Alt";
        case KeyCode::SpongeKey_KPEnter:
            return "Keypad Enter";
        default:
            break;
    }

    // Function and keypad keys are contiguous, so one label each is enough.
    if (rawCode >= GLFW_KEY_F1 && rawCode <= GLFW_KEY_F25) {
        return "F" + std::to_string(rawCode - GLFW_KEY_F1 + 1);
    }
    if (rawCode >= GLFW_KEY_KP_0 && rawCode <= GLFW_KEY_KP_9) {
        return "Keypad " + std::to_string(rawCode - GLFW_KEY_KP_0);
    }

    // Printable keys carry a layout-dependent name; GLFW reports it lower case.
    if (const char* name = glfwGetKeyName(rawCode, 0); name != nullptr) {
        std::string label{ name };
        for (auto& c : label) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
        return label;
    }

    return "Key " + std::to_string(rawCode);
}

void InputManager::pollGamepad() {
    state.padButtonPrev = state.padButtonDown;
    state.padAxisPrev   = state.padAxis;

    if (snapshot.gamepadSlot < 0) {
        return;
    }

    GLFWgamepadstate pad;
    if (!glfwGetGamepadState(snapshot.gamepadSlot, &pad)) {
        // Slot became invalid — treat as disconnect
        clearGamepad();
        return;
    }

    for (int button = 0; button <= GLFW_GAMEPAD_BUTTON_LAST; button++) {
        state.padButtonDown[button] = pad.buttons[button] == GLFW_PRESS;
    }
    for (int axis = 0; axis <= GLFW_GAMEPAD_AXIS_LAST; axis++) {
        state.padAxis[axis] = pad.axes[axis];
    }
}

}  // namespace sponge::platform::glfw::core
