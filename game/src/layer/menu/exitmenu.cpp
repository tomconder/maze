#include "layer/menu/exitmenu.hpp"

#include "maze.hpp"
#include "ui/keyhints.hpp"

#include <glm/glm.hpp>

#include <array>
#include <optional>
#include <string_view>

namespace {
game::layer::menu::ButtonMenuStyle exitStyle() {
    return {
        .name            = "exit",
        .labels          = game::layer::menu::exitMenuLabels,
        .keyHints        = game::layer::menu::exitKeyHints,
        .layout          = game::layer::menu::exitMenuLayout,
        .buttonColor     = { 0.05F, 0.05F, 0.05F, 1.F },
        .selectedColor   = { 0.84F, 0.04F, 0.04F, 0.07F },
        .backgroundColor = std::nullopt,
        .modal           = true,
    };
}
}  // namespace

namespace game::layer::menu {

ExitMenu::ExitMenu() : ButtonMenu(exitStyle()) {}

bool ExitMenu::onBack() {
    activate(static_cast<size_t>(ExitMenuItem::Continue));
    return true;
}

void ExitMenu::onSelect(const size_t item) {
    switch (static_cast<ExitMenuItem>(item)) {
        case ExitMenuItem::Continue:
            clearHoveredItems();
            resumeGame();
            break;
        case ExitMenuItem::Options:
            clearHoveredItems();
            Maze::get().getOptionMenu()->setActive(true);
            break;
        case ExitMenuItem::ReturnToMenu:
            clearHoveredItems();
            Maze::get().getIntroLayer()->setActive(true);
            Maze::get().getMazeLayer()->setActive(false);
            setActive(false);
            break;
        case ExitMenuItem::Exit:
            Maze::get().exit();
            break;
        default:
            break;
    }
}

void ExitMenu::resumeGame() {
    setActive(false);
    if (Maze::get().getMazeLayer()->isImguiActive()) {
        Maze::get().getImGuiLayer()->setActive(true);
    }
}
}  // namespace game::layer::menu
