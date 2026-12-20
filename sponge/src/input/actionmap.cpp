#include "input/actionmap.hpp"

#include "core/settings.hpp"
#include "input/gameaction.hpp"
#include "input/gamepadcode.hpp"
#include "input/inputcontext.hpp"
#include "input/keycode.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

namespace sponge::input {

namespace {
std::string bindingSettingsKey(const GameAction action) {
    return "input." + std::string(actionNames[+action]);
}
}  // namespace

static_assert(+InputContext::Menu + 1 == 2,
              "Update bindingMaps array size to match InputContext values");

void ActionMap::setActiveContext(const InputContext ctx) {
    // Menu always wins: if any layer requests Menu this frame, Menu is used
    // for the next resolveActions() call regardless of write order between
    // concurrent update and render threads. Gameplay writes are skipped
    // because Gameplay (0) is the value we reset to at the start of each frame.
    if (ctx == InputContext::Menu) {
        pendingContext.store(1, std::memory_order_release);
    }
}

void ActionMap::resolve(const DeviceState& state, InputSnapshot& snapshot) {
    // 1. Determine which device was used this frame
    updateActiveDevice(state, snapshot);

    // 2. Latch context: read what layers set last frame, reset to Gameplay (0)
    //    for the next frame. Menu (1) overrides Gameplay due to
    //    setActiveContext.
    resolvedContext = static_cast<InputContext>(
        pendingContext.exchange(0, std::memory_order_acq_rel));

    // 3. Map bindings to snapshot. A pending rebind swallows the frame so the
    //    captured key cannot also fire the action it is being bound to.
    if (pendingResetBindings.exchange(false, std::memory_order_acq_rel)) {
        resetBindings();
        // a reset cancels a capture that never got its key
        rebindAction.store(-1, std::memory_order_release);
    }
    if (captureRebind(state)) {
        snapshot.active.fill(false);
        snapshot.held.fill(false);
        snapshot.axis.fill(0.f);
    } else {
        resolveActions(state, snapshot);
    }
}

int ActionMap::getPrimaryKey(const GameAction action) const {
    for (const auto& map : bindingMaps) {
        for (const auto& binding : map[+action]) {
            if (binding.type == BindingType::Key) {
                return binding.rawCode;
            }
        }
    }
    return 0;
}

void ActionMap::setPrimaryKey(const GameAction action, const int rawCode) {
    for (auto& map : bindingMaps) {
        for (auto& binding : map[+action]) {
            if (binding.type == BindingType::Key) {
                binding.rawCode = rawCode;
                break;
            }
        }
    }
}

// Settings writes happen here, on the main thread, rather than in the menu
// layer that asked for the rebind: Settings is not thread-safe.
bool ActionMap::captureRebind(const DeviceState& state) {
    const int pending = rebindAction.load(std::memory_order_acquire);
    if (pending < 0) {
        return false;
    }

    for (int key = 0; key < keyCount; key++) {
        if (!state.keyDown[key] || state.keyPrev[key]) {
            continue;
        }
        // Simplification: no conflict check — the same key may end up on two
        // actions; add a duplicate scan here if that proves confusing.
        // Simplification: Escape cancels, so an action cannot be bound back to
        // Escape by hand; Reset to Defaults restores the ones that had it.
        if (key != +KeyCode::SpongeKey_Escape) {
            const auto action = static_cast<GameAction>(pending);
            setPrimaryKey(action, key);
            core::Settings::set(bindingSettingsKey(action),
                                static_cast<uint32_t>(key));
            core::Settings::save();
        }
        rebindAction.store(-1, std::memory_order_release);
        break;
    }

    return true;
}

void ActionMap::resetBindings() {
    for (int action = 0; action < +GameAction::Count; action++) {
        core::Settings::set(bindingSettingsKey(static_cast<GameAction>(action)),
                            static_cast<uint32_t>(0));
    }
    core::Settings::save();
    buildDefaultBindings();
}

// A stored key of 0 means "no override", so defaults survive a reset.
void ActionMap::applyBindingOverrides() {
    for (int action = 0; action < +GameAction::Count; action++) {
        const auto gameAction = static_cast<GameAction>(action);
        const auto rawCode =
            core::Settings::getUInt32(bindingSettingsKey(gameAction), 0);
        if (rawCode > 0 && rawCode < keyCount) {
            setPrimaryKey(gameAction, static_cast<int>(rawCode));
        }
    }
}

void ActionMap::updateActiveDevice(const DeviceState& state,
                                   InputSnapshot&     snapshot) {
    // Gamepad is checked first so that driver-level button aliases (e.g.
    // Start → Escape, D-pad → arrow keys) cannot force-switch the active device
    // while a physical gamepad button or axis is held.
    if (snapshot.gamepadConnected) {
        for (int axis = 0; axis < +GamepadAxis::Count; axis++) {
            const float axisValue = state.padAxis[axis];
            // Trigger axes rest at -1.0 (released) and travel to +1.0
            // (pressed). Use a midpoint threshold rather than abs() so the
            // resting position does not falsely register as active input.
            const bool isTrigger = (axis == +GamepadAxis::LeftTrigger ||
                                    axis == +GamepadAxis::RightTrigger);
            const bool axisActive =
                isTrigger ? (axisValue > -0.5f) : (std::abs(axisValue) > 0.1f);
            if (axisActive) {
                snapshot.activeDevice = ActiveDevice::Gamepad;
                lastGamepadInput      = std::chrono::steady_clock::now();
                return;
            }
        }
        for (int button = 0; button < +GamepadButton::Count; button++) {
            if (state.padButtonDown[button]) {
                snapshot.activeDevice = ActiveDevice::Gamepad;
                lastGamepadInput      = std::chrono::steady_clock::now();
                return;
            }
        }
    }

    // Fresh press only. An aliased key stays down for a frame after the
    // gamepad button releases, and held state would bounce the device back.
    // inside the grace the gamepad still owns the device, so an aliased key
    // cannot take it and fire the action again
    if (std::chrono::steady_clock::now() - lastGamepadInput >= gamepadGrace) {
        for (int key = 0; key < keyCount; key++) {
            if (state.keyDown[key] && !state.keyPrev[key]) {
                snapshot.activeDevice = ActiveDevice::KeyboardMouse;
                return;
            }
        }
    }
    for (int button = 0; button < mouseButtonCount; button++) {
        if (state.mouseDown[button] && !state.mousePrev[button]) {
            snapshot.activeDevice = ActiveDevice::KeyboardMouse;
            return;
        }
    }
    // Cursor drift is passive — a resting hand clears half a pixel — so it
    // only takes the device once the gamepad grace has run out. A click above
    // is deliberate and takes it straight away.
    if (std::chrono::steady_clock::now() - lastGamepadInput >= gamepadGrace &&
        (std::abs(state.cursorDeltaX) > 0.5 ||
         std::abs(state.cursorDeltaY) > 0.5)) {
        snapshot.activeDevice = ActiveDevice::KeyboardMouse;
    }
}

ActionMap::BindingState
    ActionMap::evaluateBinding(const InputBinding&  binding,
                               const DeviceState&   device,
                               const InputSnapshot& snapshot) {
    const auto& [type, rawCode, axisScale, deadzone] = binding;

    BindingState state;

    // Suppress keyboard and mouse bindings when gamepad is active to prevent
    // D-pad ghost-firing arrow key events (driver-level aliasing).
    const bool gamepadActive = snapshot.activeDevice == ActiveDevice::Gamepad;

    switch (type) {
        case BindingType::Key:
            if (!gamepadActive && rawCode > 0 && rawCode < keyCount) {
                state.held = device.keyDown[rawCode];
                state.active =
                    device.keyDown[rawCode] && !device.keyPrev[rawCode];
                state.axis = state.held ? axisScale : 0.f;
            }
            break;
        case BindingType::MouseAxisX:
        case BindingType::MouseAxisY:
            if (!gamepadActive) {
                const double delta = type == BindingType::MouseAxisX ?
                                         device.cursorDeltaX :
                                         device.cursorDeltaY;
                state.axis         = static_cast<float>(delta) * axisScale;
                state.held         = std::abs(state.axis) > deadzone;
                state.active       = state.held;
            }
            break;
        case BindingType::GamepadButton:
            if (snapshot.gamepadConnected && rawCode >= 0 &&
                rawCode < +GamepadButton::Count) {
                state.held   = device.padButtonDown[rawCode];
                state.active = state.held && !device.padButtonPrev[rawCode];
                state.axis   = state.held ? axisScale : 0.f;
            }
            break;
        case BindingType::GamepadAxis:
            if (snapshot.gamepadConnected && rawCode >= 0 &&
                rawCode < +GamepadAxis::Count) {
                const auto withDeadzone = [&](const float value) {
                    const float scaled = value * axisScale;
                    return std::abs(scaled) < deadzone ? 0.f : scaled;
                };
                const float prev = withDeadzone(device.padAxisPrev[rawCode]);
                state.axis       = withDeadzone(device.padAxis[rawCode]);
                state.held       = state.axis > 0.f;
                state.active     = state.held && prev <= 0.f;
            }
            break;
    }
    return state;
}

void ActionMap::latchAction(const size_t action, InputSnapshot& snapshot) {
    // One action per press. The button bounces on release: the pad reports
    // a second down/up a few ms later. So the latch is held until the
    // action has been released for the whole debounce.
    const auto now = std::chrono::steady_clock::now();
    if (snapshot.held[action]) {
        lastHeld[action] = now;
    } else if (now - lastHeld[action] >= releaseDebounce) {
        actionLatched[action] = false;
    }

    if (snapshot.active[action]) {
        if (actionLatched[action]) {
            snapshot.active[action] = false;
        } else {
            actionLatched[action] = true;
        }
    }
}

void ActionMap::resolveActions(const DeviceState& state,
                               InputSnapshot&     snapshot) {
    const auto& bindingMap = bindingMaps[static_cast<uint8_t>(resolvedContext)];
    snapshot.active.fill(false);
    snapshot.held.fill(false);
    snapshot.axis.fill(0.f);

    for (size_t action = 0; action < +GameAction::Count; action++) {
        for (const auto& binding : bindingMap[action]) {
            const auto [held, active, axis] =
                evaluateBinding(binding, state, snapshot);

            snapshot.held[action]   = snapshot.held[action] || held;
            snapshot.active[action] = snapshot.active[action] || active;
            // Highest-magnitude binding wins
            if (std::abs(axis) > std::abs(snapshot.axis[action])) {
                snapshot.axis[action] = axis;
            }
        }
        latchAction(action, snapshot);
    }
}

namespace {
InputBinding key(const KeyCode code, const float scale = 1.f) {
    return { .type = BindingType::Key, .rawCode = +code, .axisScale = scale };
}

InputBinding padButton(const GamepadButton button) {
    return { .type = BindingType::GamepadButton, .rawCode = +button };
}

InputBinding padAxis(const GamepadAxis axis, const float scale,
                     const float deadzone) {
    return { .type      = BindingType::GamepadAxis,
             .rawCode   = +axis,
             .axisScale = scale,
             .deadzone  = deadzone };
}

InputBinding mouseAxisX(const float scale) {
    return { .type = BindingType::MouseAxisX, .axisScale = scale };
}

InputBinding mouseAxisY(const float scale) {
    return { .type = BindingType::MouseAxisY, .axisScale = scale };
}
}  // namespace

void ActionMap::buildDefaultBindings() {
    auto& menu     = bindingMaps[+InputContext::Menu];
    auto& gameplay = bindingMaps[+InputContext::Gameplay];

    constexpr float keyboardSpeed   = 0.075f;  // keyboard movement speed
    constexpr float mouseSpeed      = 0.125f;  // mouse look sensitivity
    constexpr float gamepadLook     = 0.5f;    // gamepad look sensitivity
    constexpr float gamepadDeadZone = 0.2f;    // gamepad axis deadzone

    // ── Menu ──────────────────────────────────────────────────────────────
    menu[+GameAction::MenuUp] = {
        key(KeyCode::SpongeKey_Up),
        key(KeyCode::SpongeKey_KP8),
        padButton(GamepadButton::DpadUp),
        padAxis(GamepadAxis::LeftY, -1.f, gamepadDeadZone),
    };
    menu[+GameAction::MenuDown] = {
        key(KeyCode::SpongeKey_Down),
        key(KeyCode::SpongeKey_KP2),
        padButton(GamepadButton::DpadDown),
        padAxis(GamepadAxis::LeftY, 1.f, gamepadDeadZone),
    };
    menu[+GameAction::MenuLeft] = {
        key(KeyCode::SpongeKey_Left),
        key(KeyCode::SpongeKey_KP4),
        padButton(GamepadButton::DpadLeft),
    };
    menu[+GameAction::MenuRight] = {
        key(KeyCode::SpongeKey_Right),
        key(KeyCode::SpongeKey_KP6),
        padButton(GamepadButton::DpadRight),
    };
    menu[+GameAction::MenuConfirm] = {
        key(KeyCode::SpongeKey_Enter),
        key(KeyCode::SpongeKey_KPEnter),
        key(KeyCode::SpongeKey_Space),
        padButton(GamepadButton::A),
    };
    menu[+GameAction::MenuBack] = {
        key(KeyCode::SpongeKey_Escape),
        padButton(GamepadButton::B),
    };
    // Restores a screen's defaults; only the Keyboard tab reads it.
    menu[+GameAction::MenuReset] = {
        key(KeyCode::SpongeKey_R),
        padButton(GamepadButton::Y),
    };

    // Category tabs on the menu screens.
    menu[+GameAction::TabPrev] = {
        key(KeyCode::SpongeKey_Q),
        padButton(GamepadButton::LeftBumper),
    };
    menu[+GameAction::TabNext] = {
        key(KeyCode::SpongeKey_E),
        padButton(GamepadButton::RightBumper),
    };

    // ── Gameplay ──────────────────────────────────────────────────────────
    gameplay[+GameAction::MoveForward] = {
        key(KeyCode::SpongeKey_W, keyboardSpeed),
        key(KeyCode::SpongeKey_Up, keyboardSpeed),
        padAxis(GamepadAxis::LeftY, -keyboardSpeed, gamepadDeadZone),
    };
    gameplay[+GameAction::MoveBack] = {
        key(KeyCode::SpongeKey_S, keyboardSpeed),
        key(KeyCode::SpongeKey_Down, keyboardSpeed),
        padAxis(GamepadAxis::LeftY, keyboardSpeed, gamepadDeadZone),
    };
    gameplay[+GameAction::MoveLeft] = {
        key(KeyCode::SpongeKey_A, keyboardSpeed),
        key(KeyCode::SpongeKey_Left, keyboardSpeed),
        padAxis(GamepadAxis::LeftX, -keyboardSpeed, gamepadDeadZone),
    };
    gameplay[+GameAction::MoveRight] = {
        key(KeyCode::SpongeKey_D, keyboardSpeed),
        key(KeyCode::SpongeKey_Right, keyboardSpeed),
        padAxis(GamepadAxis::LeftX, keyboardSpeed, gamepadDeadZone),
    };
    gameplay[+GameAction::LookHorizontal] = {
        mouseAxisX(mouseSpeed),
        padAxis(GamepadAxis::RightX, gamepadLook, gamepadDeadZone),
    };
    gameplay[+GameAction::LookVertical] = {
        mouseAxisY(mouseSpeed),
        padAxis(GamepadAxis::RightY, gamepadLook, gamepadDeadZone),
    };
    gameplay[+GameAction::Pause] = {
        key(KeyCode::SpongeKey_Escape),
        padButton(GamepadButton::Start),
        padButton(GamepadButton::Back),
    };

    // ── Toggle actions (both contexts) ───────────────────────────────────────
    menu[+GameAction::ToggleDebugUI] = {
        key(KeyCode::SpongeKey_GraveAccent),
    };
    gameplay[+GameAction::ToggleDebugUI] = {
        key(KeyCode::SpongeKey_GraveAccent),
    };
    menu[+GameAction::ToggleFps] = {
        key(KeyCode::SpongeKey_F3),
    };
    gameplay[+GameAction::ToggleFps] = {
        key(KeyCode::SpongeKey_F3),
    };

    applyBindingOverrides();
}

}  // namespace sponge::input
