#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "input/gameaction.hpp"
#include "ui/keyhints.hpp"
#include "ui/menulayout.hpp"
#include "ui/rowlayout.hpp"

namespace game::layer::menu {

inline constexpr std::array<ui::KeyHint, 4> keyMapKeyHints = {
    ui::KeyHint{ "keyboard_arrows_vertical", "xbox_dpad_vertical", "Navigate" },
    ui::KeyHint{ "keyboard_enter", "xbox_button_a", "Rebind" },
    ui::KeyHint{ "keyboard_escape", "xbox_button_b", "Back" },
    ui::KeyHint{ "keyboard_r", "xbox_button_y", "Reset to Defaults", true },
};

struct BindingRow {
    sponge::input::GameAction action;
    std::string_view          label;
};

// Menu navigation is absent on purpose: rebinding it could leave no way out of
// this screen.
inline constexpr std::array bindingRows = {
    BindingRow{ sponge::input::GameAction::MoveForward, "Move Forward" },
    BindingRow{ sponge::input::GameAction::MoveBack, "Move Back" },
    BindingRow{ sponge::input::GameAction::MoveLeft, "Move Left" },
    BindingRow{ sponge::input::GameAction::MoveRight, "Move Right" },
    BindingRow{ sponge::input::GameAction::Pause, "Pause" },
#ifdef ENABLE_IMGUI
    BindingRow{ sponge::input::GameAction::ToggleDebugUI, "Debug UI" },
#endif
    BindingRow{ sponge::input::GameAction::ToggleFps, "FPS Counter" },
};

inline constexpr size_t keyMapRowCount = bindingRows.size();

// Every row of the keyboard tab is a label and a value. Needs no window.
void layoutKeyMapRows(const ui::MenuLayout& layout, const ui::RowText& text);

}  // namespace game::layer::menu
