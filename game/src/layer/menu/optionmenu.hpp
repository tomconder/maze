#pragma once

#include "core/window.hpp"
#include "layer/menu/optionrows.hpp"
#include "layer/menu/scrollmenu.hpp"
#include "ui/checkbox.hpp"
#include "ui/confirmdialog.hpp"
#include "ui/selectlist.hpp"
#include "ui/slider.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace game::layer::menu {

class OptionMenu final : public ScrollMenu {
public:
    OptionMenu();

    void onAttach() override;

private:
    // Every row applies as soon as it changes. A display mode change opens
    // the confirm layer and is undone unless it is accepted.
    std::vector<sponge::core::Resolution> availableResolutions;
    std::vector<sponge::core::Resolution> filteredResolutions;
    std::vector<AspectRatioFilter>        validAspectRatioFilters;
    std::vector<std::string_view>         aspectLabels;
    std::vector<std::string>              resolutionLabels;
    std::optional<size_t>                 currentAspectRatioIndex;
    std::optional<size_t>                 currentResolutionIndex;

    // The display mode a change replaced, until the player accepts it.
    std::optional<sponge::core::DisplayMode> previousDisplayMode;

    std::unique_ptr<ui::SelectList> aspectRatioList;
    std::unique_ptr<ui::SelectList> resolutionList;
    std::unique_ptr<ui::SelectList> displayModeList;
    std::unique_ptr<ui::SelectList> shadowQualityList;
    std::unique_ptr<ui::SelectList> renderScaleList;
    std::unique_ptr<ui::SelectList> antiAliasingList;
    std::unique_ptr<ui::Slider>     frameRateSlider;
    // By row; null for the rows that are not checkboxes.
    std::array<std::unique_ptr<ui::Checkbox>, optionRowCount> checkboxes;

    // Widget backing a row, or nullptr when the row is not of that kind.
    ui::SelectList* listFor(OptionMenuItem item) const;
    ui::Checkbox*   checkboxFor(OptionMenuItem item) const;
    bool            isChecked(OptionMenuItem item) const;

    // The applied index the dot strip lights for the cycling rows.
    std::optional<size_t> appliedIndexFor(OptionMenuItem item) const;

    size_t findAspectRatioIndex(uint32_t width, uint32_t height) const;

    void cycleList(OptionMenuItem item, int delta);

    void togglePending(OptionMenuItem item);

    void filterResolutions();

    // The slider's frame rate. Applies it to the loop when the cap is on, and
    // saves it to Settings; save chooses whether the write reaches disk now
    // (a discrete step) or waits for the drag to end.
    uint32_t frameRate() const;
    void     applyFrameRate(bool save);

    // The mode asks to be kept; the resolution applies and saves at once.
    void applyDisplayMode();
    void applyResolution();

    // Keeps or undoes the mode change the dialog asked about. No-op while
    // Pending.
    void resolveDisplayChange(ui::ConfirmResult result);

    void syncPendingCheckboxState();

    void updateChangeStatus();

    void resetSelectionToCurrentState();

    void renderRowLabel(sponge::render::DrawList& list, size_t row, float y,
                        std::string_view label, const glm::vec3& color) const;

protected:
    bool takesInput() const override;

    bool isSelectable(size_t row) const override;

    void onOpened() override;

    void onClosed() override;

    void renderRow(sponge::render::DrawList& list, size_t row,
                   float y) override;

    void onRowKeys(size_t                              row,
                   const sponge::input::InputSnapshot& input) override;

    bool onConfirm(size_t row) override;

    bool onRowPressed(size_t row, const glm::vec2& mouse) override;

    void onRowDrag(size_t row, const glm::vec2& mouse) override;

    void onRowReleased(size_t row) override;

    void onFontSizeChanged() override;

    void layoutRows(const ui::MenuLayout& menuLayout,
                    const ui::RowText&    text) override;

    void onResized(uint32_t width, uint32_t height) override;
};

}  // namespace game::layer::menu
