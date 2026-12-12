#include "layer/menu/keymapmenu.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>

#include "input/gameaction.hpp"
#include "maze.hpp"
#include "platform/glfw/core/application.hpp"
#include "platform/glfw/core/inputmanager.hpp"
#include "ui/keyhints.hpp"
#include "ui/rowlayout.hpp"
#include "ui/rowparts.hpp"

namespace {
constexpr std::string_view captureMessage = "Press a key";

constexpr glm::vec3 textColor    = { 1.F, 1.F, 1.F };
constexpr glm::vec3 captureColor = { 1.F, 0.84F, 0.2F };

using game::layer::menu::bindingRows;

constexpr size_t rowCount = game::layer::menu::keyMapRowCount;

constexpr size_t resetHint = 3;  // Reset to Defaults in keyMapKeyHints

game::layer::menu::ScrollMenuStyle keyMapStyle() {
    return {
        .name       = "keymap",
        .tab        = game::ui::OptionTab::Keyboard,
        .rowCount   = rowCount,
        .keyHints   = game::layer::menu::keyMapKeyHints,
        .actionHint = resetHint,
    };
}

sponge::platform::glfw::core::InputManager& inputManager() {
    return sponge::platform::glfw::core::Application::get().getInputManager();
}
}  // namespace

namespace game::layer::menu {

KeyMapMenu::KeyMapMenu() : ScrollMenu(keyMapStyle()) {}

void KeyMapMenu::onAttach() {
    ScrollMenu::onAttach();
    recalculateLayout();
}

void KeyMapMenu::layoutRows(const ui::MenuLayout& menuLayout,
                            const ui::RowText&    text) {
    layoutKeyMapRows(menuLayout, text);
}

bool KeyMapMenu::onUpdate(const double elapsedTime) {
    // The capture frame reports no actions at all, so nothing in the base fires
    // on the key being bound.
    if (rebindingRow && !inputManager().isRebinding()) {
        rebindingRow.reset();
    }
    return ScrollMenu::onUpdate(elapsedTime);
}

bool KeyMapMenu::takesInput() const {
    return !rebindingRow && !Maze::get().getConfirmMenu()->isActive();
}

void KeyMapMenu::renderRow(const size_t row, const float y) {
    const auto& labelFont = menuFont();
    const auto  labelSize = menuFontSize();

    const bool capturing = rebindingRow == row;
    const auto value =
        capturing ? std::string(captureMessage) :
                    sponge::platform::glfw::core::InputManager::keyLabel(
                        inputManager().getPrimaryKey(bindingRows[row].action));
    const auto valueWidth =
        static_cast<float>(labelFont->getLength(value, labelSize));
    const auto labelRect = ui::partRect(rowNode(row), ui::labelPart, y);
    const auto valueRect =
        ui::partRect(rowNode(row), ui::bindingparts::value, y);

    labelFont->beginPass(labelSize);
    labelFont->render(bindingRows[row].label, { labelRect.x, labelRect.y },
                      textColor);
    labelFont->render(value, { valueRect.x - valueWidth, valueRect.y },
                      capturing ? captureColor : textColor);
    labelFont->endPass();
}

void KeyMapMenu::onRowKeys(const size_t /*row*/,
                           const sponge::input::InputSnapshot& input) {
    using sponge::input::GameAction;
    if (input.isActive(GameAction::MenuReset)) {
        inputManager().consumeActive(GameAction::MenuReset);
        askReset();
    }
}

bool KeyMapMenu::onConfirm(const size_t row) {
    startRebind(row);
    return true;
}

void KeyMapMenu::onActionHint() {
    askReset();
}

bool KeyMapMenu::onRowPressed(const size_t row, const glm::vec2& /*mouse*/) {
    startRebind(row);
    return false;
}

void KeyMapMenu::startRebind(const size_t row) {
    rebindingRow = row;
    inputManager().requestRebind(bindingRows[row].action);
}

void KeyMapMenu::askReset() {
    clearHoveredItems();
    Maze::get().getConfirmMenu()->show(
        resetBindingsTitle, resetBindingsMessage,
        [](const ui::ConfirmResult result) {
            if (result == ui::ConfirmResult::Accepted) {
                inputManager().requestResetBindings();
            }
        },
        0.F, false);
}
}  // namespace game::layer::menu
