#pragma once

#include "input/gamepadcode.hpp"
#include "input/keycode.hpp"
#include "input/mousecode.hpp"

#include <array>

namespace sponge::input {

inline constexpr int keyCount         = +KeyCode::SpongeKey_Menu + 1;
inline constexpr int mouseButtonCount = 8;

// Raw state of the keyboard, mouse and gamepad for this frame and the one
// before. The platform fills it on the main thread, and ActionMap reads it.
struct DeviceState {
    std::array<bool, keyCount>         keyDown{};
    std::array<bool, keyCount>         keyPrev{};
    std::array<bool, mouseButtonCount> mouseDown{};
    std::array<bool, mouseButtonCount> mousePrev{};

    double cursorDeltaX = 0.0;
    double cursorDeltaY = 0.0;

    std::array<bool, +GamepadButton::Count> padButtonDown{};
    std::array<bool, +GamepadButton::Count> padButtonPrev{};
    std::array<float, +GamepadAxis::Count>  padAxis{};
    std::array<float, +GamepadAxis::Count>  padAxisPrev{};
};

}  // namespace sponge::input
