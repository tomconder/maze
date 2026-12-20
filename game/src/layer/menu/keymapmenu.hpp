#pragma once

#include "layer/menu/keymaprows.hpp"
#include "layer/menu/scrollmenu.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace game::layer::menu {

class KeyMapMenu final : public ScrollMenu {
public:
    KeyMapMenu();

    bool onUpdate(double elapsedTime) override;

private:
    // Row waiting for a key, while InputManager captures the next press.
    std::optional<size_t> rebindingRow;

    void startRebind(size_t row);

    void askReset();

protected:
    // The row being bound takes the input itself, and so does the prompt over
    // this screen.
    bool takesInput() const override;

    void renderRow(sponge::render::DrawList& list, size_t row,
                   float y) override;

    void layoutRows(const ui::MenuLayout& menuLayout,
                    const ui::RowText&    text) override;

    void onRowKeys(size_t                              row,
                   const sponge::input::InputSnapshot& input) override;

    bool onConfirm(size_t row) override;

    void onActionHint() override;

    bool onRowPressed(size_t row, const glm::vec2& mouse) override;
};

}  // namespace game::layer::menu
