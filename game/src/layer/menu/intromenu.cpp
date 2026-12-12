#include "layer/menu/intromenu.hpp"

#include "maze.hpp"
#include "ui/keyhints.hpp"

#include <glm/glm.hpp>

namespace {
game::layer::menu::ButtonMenuStyle introStyle() {
    return {
        .name            = "intro",
        .labels          = game::layer::menu::introMenuLabels,
        .keyHints        = game::layer::menu::introKeyHints,
        .layout          = game::layer::menu::introMenuLayout,
        .buttonColor     = { 0.F, 0.F, 0.F, 0.F },
        .selectedColor   = { 0.84F, 0.04F, 0.04F, 0.07F },
        .backgroundColor = glm::vec4{ 0.12F, 0.19F, 0.29F, 1.F },
    };
}
}  // namespace

namespace game::layer::menu {

IntroMenu::IntroMenu() : ButtonMenu(introStyle()) {}

void IntroMenu::beginFadeIn(const double duration) {
    isFadingIn        = true;
    fadeInDuration    = duration;
    fadeInAccumulator = 0.0;
    setActive(true);
}

bool IntroMenu::takesInput() const {
    return !isFadingIn && ButtonMenu::takesInput();
}

bool IntroMenu::onUpdate(const double elapsedTime) {
    const bool running = ButtonMenu::onUpdate(elapsedTime);

    if (isFadingIn && !Maze::get().isOptionsOpen()) {
        fadeInAccumulator += elapsedTime;
        if (fadeInAccumulator >= fadeInDuration) {
            isFadingIn = false;
        }
    }
    return running;
}

void IntroMenu::onSelect(const size_t item) {
    switch (static_cast<IntroMenuItem>(item)) {
        case IntroMenuItem::NewGame:
            clearHoveredItems();
            setActive(false);
            if (Maze::get().getMazeLayer()->isLoaded()) {
                Maze::get().getMazeLayer()->activate();
            } else {
                Maze::get().getLoadingLayer()->setActive(true);
            }
            break;
        case IntroMenuItem::Options:
            clearHoveredItems();
            Maze::get().getOptionMenu()->setActive(true);
            break;
        case IntroMenuItem::Quit:
            Maze::get().exit();
            break;
        default:
            break;
    }
}
}  // namespace game::layer::menu
