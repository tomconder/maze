#pragma once

#include <cstdint>

namespace sponge::input {

// inspired by glfw3.h
enum class GamepadButton : uint8_t {
    A           = 0,
    B           = 1,
    X           = 2,
    Y           = 3,
    LeftBumper  = 4,
    RightBumper = 5,
    Back        = 6,
    Start       = 7,
    Guide       = 8,
    LeftThumb   = 9,
    RightThumb  = 10,
    DpadUp      = 11,
    DpadRight   = 12,
    DpadDown    = 13,
    DpadLeft    = 14,
    Count,
};

// inspired by glfw3.h
enum class GamepadAxis : uint8_t {
    LeftX        = 0,
    LeftY        = 1,
    RightX       = 2,
    RightY       = 3,
    LeftTrigger  = 4,
    RightTrigger = 5,
    Count,
};

constexpr int operator+(const GamepadButton button) noexcept {
    return static_cast<int>(button);
}

constexpr int operator+(const GamepadAxis axis) noexcept {
    return static_cast<int>(axis);
}

}  // namespace sponge::input
