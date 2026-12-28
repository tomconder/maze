#include "layer/menu/optionmenu.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numeric>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include "app/application.hpp"
#include "core/settings.hpp"
#include "core/window.hpp"
#include "input/gameaction.hpp"
#include "maze.hpp"
#include "thread/mazerenderframe.hpp"
#include "ui/button.hpp"
#include "ui/checkbox.hpp"
#include "ui/keyhints.hpp"
#include "ui/rowlayout.hpp"
#include "ui/rowparts.hpp"
#include "ui/selectlist.hpp"

namespace {
using game::layer::menu::AspectRatioFilter;

constexpr auto aspectRatioFilters = std::to_array<AspectRatioFilter>({
    { .label = "4:3", .numerator = 4, .denominator = 3 },
    { .label = "5:3", .numerator = 5, .denominator = 3 },
    { .label = "5:4", .numerator = 5, .denominator = 4 },
    { .label = "16:9", .numerator = 16, .denominator = 9 },
    {
        .label       = "~16:9",
        .numerator   = 16,
        .denominator = 9,
        .approximate = true,
    },
    { .label = "16:10", .numerator = 16, .denominator = 10 },
    { .label = "25:16", .numerator = 25, .denominator = 16 },
});

constexpr float confirmSeconds = 15.F;

constexpr glm::vec3 textColor          = { 1.F, 1.F, 1.F };
constexpr glm::vec3 arrowDisabledColor = { 0.4F, 0.4F, 0.4F };
constexpr glm::vec3 headingColor       = { 0.6F, 0.6F, 0.6F };

// The slider holds 0 to 1; the frame rate is that across the range.
constexpr float frameRateSpan = static_cast<float>(
    game::layer::menu::maxFrameRate - game::layer::menu::minFrameRate);

// One key press or arrow click moves the frame rate slider 5 frames a second.
constexpr float frameRateSliderStep = 5.F / frameRateSpan;

constexpr const char* frameRateCapKey = "video.frameRateCap";
constexpr const char* maxFrameRateKey = "video.maxFrameRate";

std::string resolutionLabel(const sponge::core::Resolution& res) {
    return fmt::format("{} × {}", res.width, res.height);
}

void saveSetting(const char* key, const uint32_t value) {
    sponge::core::Settings::set(key, value);
    sponge::core::Settings::save();
}

float frameRateToSlider(const uint32_t fps) {
    const auto clamped = std::clamp(fps, game::layer::menu::minFrameRate,
                                    game::layer::menu::maxFrameRate);
    return static_cast<float>(clamped - game::layer::menu::minFrameRate) /
           frameRateSpan;
}

bool matchesAspectRatio(const AspectRatioFilter& filter, const uint32_t width,
                        const uint32_t height) {
    const auto fg    = std::gcd(filter.numerator, filter.denominator);
    const auto g     = std::gcd(width, height);
    const bool exact = width / g == filter.numerator / fg &&
                       height / g == filter.denominator / fg;
    if (filter.approximate) {
        const float ratio =
            static_cast<float>(width) / static_cast<float>(height);
        const float target = static_cast<float>(filter.numerator) /
                             static_cast<float>(filter.denominator);
        return !exact && std::abs(ratio - target) / target <= 0.01F;
    }
    return exact;
}

static_assert(game::layer::menu::displayModeLabels.size() ==
              static_cast<size_t>(sponge::core::DisplayMode::Count));

using game::layer::menu::OptionMenuItem;
using game::layer::menu::optionRows;

constexpr size_t rowCount = game::layer::menu::optionRowCount;

// A heading is a label only: it is never selected, hovered or clicked.
constexpr bool isHeading(const OptionMenuItem item) {
    return game::layer::menu::optionRows[static_cast<size_t>(item)].kind ==
           game::layer::menu::OptionRowKind::Heading;
}

// The list rows show the enum values in order.
static_assert(game::layer::menu::aaModeCount ==
              static_cast<size_t>(game::thread::AntiAliasing::Count));
static_assert(game::layer::menu::shadowQualityCount ==
              static_cast<size_t>(game::layer::ShadowQuality::Count));

// The step nearest to a saved percent, for a value the list does not hold.
size_t renderScaleIndex(const uint32_t percent) {
    const auto& steps = game::layer::menu::renderScaleSteps;
    size_t      best  = 0;
    for (size_t i = 1; i < steps.size(); i++) {
        const auto distance = [percent](const uint32_t step) {
            return step > percent ? step - percent : percent - step;
        };
        if (distance(steps[i]) < distance(steps[best])) {
            best = i;
        }
    }
    return best;
}

game::layer::menu::ScrollMenuStyle optionStyle() {
    return {
        .name     = "options",
        .tab      = game::ui::OptionTab::Display,
        .rowCount = rowCount,
        .keyHints = game::layer::menu::adjustKeyHints,
        .firstRow = static_cast<size_t>(OptionMenuItem::DisplayMode),
    };
}
}  // namespace

namespace game::layer::menu {

OptionMenu::OptionMenu() : ScrollMenu(optionStyle()) {}

std::optional<size_t>
    OptionMenu::appliedIndexFor(const OptionMenuItem item) const {
    switch (item) {
        case OptionMenuItem::AspectRatio:
            return currentAspectRatioIndex;
        case OptionMenuItem::Resolution:
            return currentResolutionIndex;
        case OptionMenuItem::DisplayMode:
            return static_cast<size_t>(game::Maze::get().getDisplayMode());
        case OptionMenuItem::AntiAliasing:
            return static_cast<size_t>(game::Maze::get().getAntiAliasing());
        case OptionMenuItem::ShadowQuality:
            return static_cast<size_t>(
                game::Maze::get().getMazeLayer()->getShadowQuality());
        case OptionMenuItem::RenderScale:
            return renderScaleIndex(
                game::Maze::get().getMazeLayer()->getRenderScalePercent());
        default:
            return std::nullopt;
    }
}

size_t OptionMenu::findAspectRatioIndex(const uint32_t width,
                                        const uint32_t height) const {
    const auto g  = std::gcd(width, height);
    const auto rw = width / g;
    const auto rh = height / g;
    auto it = std::ranges::find_if(validAspectRatioFilters, [&](const auto& f) {
        const auto fg = std::gcd(f.numerator, f.denominator);
        return !f.approximate && rw == f.numerator / fg &&
               rh == f.denominator / fg;
    });
    if (it != validAspectRatioFilters.end()) {
        return static_cast<size_t>(
            std::distance(validAspectRatioFilters.begin(), it));
    }
    it = std::ranges::find_if(validAspectRatioFilters, [&](const auto& f) {
        return matchesAspectRatio(f, width, height);
    });
    return it != validAspectRatioFilters.end() ?
               static_cast<size_t>(
                   std::distance(validAspectRatioFilters.begin(), it)) :
               0;
}

void OptionMenu::onAttach() {
    ScrollMenu::onAttach();

    availableResolutions = sponge::app::Application::getAvailableResolutions();

    validAspectRatioFilters.clear();
    for (const auto& f : aspectRatioFilters) {
        if (std::ranges::any_of(availableResolutions, [&](const auto& res) {
                return matchesAspectRatio(f, res.width, res.height);
            })) {
            validAspectRatioFilters.push_back(f);
        }
    }

    aspectLabels.clear();
    for (const auto& f : validAspectRatioFilters) {
        aspectLabels.push_back(f.label);
    }
    resolutionLabels.clear();
    for (const auto& res : availableResolutions) {
        resolutionLabels.push_back(resolutionLabel(res));
    }

    const ui::SelectListCreateInfo selectCreateInfo{
        .font               = menuFont(),
        .fontSize           = menuFontSize(),
        .textColor          = textColor,
        .arrowDisabledColor = arrowDisabledColor,
    };
    // tabular figures: aspect ratio/resolution digits shouldn't shift width
    // as the player cycles through values
    auto numericCreateInfo           = selectCreateInfo;
    numericCreateInfo.tabularFigures = true;
    aspectRatioList   = std::make_unique<ui::SelectList>(numericCreateInfo);
    resolutionList    = std::make_unique<ui::SelectList>(numericCreateInfo);
    displayModeList   = std::make_unique<ui::SelectList>(selectCreateInfo);
    shadowQualityList = std::make_unique<ui::SelectList>(selectCreateInfo);
    renderScaleList   = std::make_unique<ui::SelectList>(selectCreateInfo);
    antiAliasingList  = std::make_unique<ui::SelectList>(selectCreateInfo);

    for (size_t row = 0; row < optionRows.size(); row++) {
        if (optionRows[row].kind == OptionRowKind::Checkbox) {
            checkboxes[row] = std::make_unique<ui::Checkbox>();
        }
    }

    aspectRatioList->setItems({ aspectLabels.begin(), aspectLabels.end() });

    displayModeList->setItems(
        { displayModeLabels.begin(), displayModeLabels.end() });
    shadowQualityList->setItems({ "Low", "Medium", "High" });
    renderScaleList->setItems(
        { renderScaleLabels.begin(), renderScaleLabels.end() });
    antiAliasingList->setItems({ "Off", "FXAA", "TAA" });

    const auto window        = Maze::get().getWindow();
    const auto currentWidth  = window->getWidth();
    const auto currentHeight = window->getHeight();

    for (size_t row = 0; row < optionRows.size(); row++) {
        if (auto* const list = listFor(optionRows[row].item); list != nullptr) {
            list->attach(rowNode(row));
        }
    }

    frameRateSlider = std::make_unique<ui::Slider>(ui::SliderCreateInfo{
        .font               = menuFont(),
        .fontSize           = menuFontSize(),
        .textColor          = textColor,
        .arrowDisabledColor = arrowDisabledColor,
    });
    frameRateSlider->attach(
        rowNode(static_cast<size_t>(OptionMenuItem::MaxFrameRate)));

    for (size_t row = 0; row < optionRows.size(); row++) {
        if (auto* const box = checkboxFor(optionRows[row].item);
            box != nullptr) {
            box->attach(rowNode(row));
        }
    }
    onFontSizeChanged();

    syncPendingCheckboxState();

    aspectRatioList->setSelectedIndex(
        findAspectRatioIndex(currentWidth, currentHeight));

    filterResolutions();
}

bool OptionMenu::takesInput() const {
    // the prompt over this screen takes the keys while it is open
    return !Maze::get().getConfirmMenu()->isActive();
}

bool OptionMenu::isSelectable(const size_t row) const {
    const auto item = static_cast<OptionMenuItem>(row);
    // The slider is a label until the cap is on.
    return !isHeading(item) && (item != OptionMenuItem::MaxFrameRate ||
                                isChecked(OptionMenuItem::FrameRateCap));
}

void OptionMenu::onOpened() {
    resetSelectionToCurrentState();
}

void OptionMenu::onClosed() {
    resetSelectionToCurrentState();
}

void OptionMenu::renderRowLabel(sponge::render::DrawList& list,
                                const size_t row, const float y,
                                const std::string_view label,
                                const glm::vec3&       color) const {
    const auto& labelFont = menuFont();
    const auto  rect      = ui::partRect(rowNode(row), ui::labelPart, y);
    list.text(*labelFont, menuFontSize(), label, { rect.x, rect.y }, color);
}

void OptionMenu::renderRow(sponge::render::DrawList& list, const size_t row,
                           const float y) {
    const auto item  = optionRows[row].item;
    const auto label = optionRows[row].label;
    if (isHeading(item)) {
        renderRowLabel(list, row, y, label, headingColor);
    } else if (item == OptionMenuItem::MaxFrameRate) {
        frameRateSlider->onUpdate(list, y, label);
    } else if (auto* const selectList = listFor(item); selectList != nullptr) {
        selectList->setAppliedIndex(appliedIndexFor(item));
        selectList->onUpdate(list, y, label);
    } else {
        renderRowLabel(list, row, y, label, textColor);
        checkboxFor(item)->onUpdate(list, y);
    }
}

void OptionMenu::onRowKeys(const size_t                        row,
                           const sponge::input::InputSnapshot& input) {
    using sponge::input::GameAction;
    const auto item = static_cast<OptionMenuItem>(row);
    if (item == OptionMenuItem::MaxFrameRate) {
        if (frameRateSlider->stepFromKeys(input, frameRateSliderStep)) {
            applyFrameRate(true);
        }
        return;
    }
    if (input.isActive(GameAction::MenuLeft)) {
        cycleList(item, -1);
    }
    if (input.isActive(GameAction::MenuRight)) {
        cycleList(item, 1);
    }
}

bool OptionMenu::onConfirm(const size_t row) {
    togglePending(static_cast<OptionMenuItem>(row));
    return true;
}

bool OptionMenu::onRowPressed(const size_t row, const glm::vec2& mouse) {
    const auto y    = std::get<1>(rowRect(row));
    const auto item = static_cast<OptionMenuItem>(row);
    if (item == OptionMenuItem::MaxFrameRate) {
        const auto press = frameRateSlider->press(mouse.x, frameRateSliderStep);
        if (press != ui::SliderPress::None) {
            applyFrameRate(press == ui::SliderPress::Stepped);
        }
        return press == ui::SliderPress::Dragged;
    }
    if (auto* const list = listFor(item); list != nullptr) {
        if (list->isInsideLeft(mouse.x)) {
            cycleList(item, -1);
        } else if (list->isInsideRight(mouse.x)) {
            cycleList(item, 1);
        }
    } else if (checkboxFor(item)->isInside(mouse.x, mouse.y, y)) {
        togglePending(item);
    }
    return false;
}

void OptionMenu::onRowDrag(const size_t /*row*/, const glm::vec2& mouse) {
    frameRateSlider->setValue(frameRateSlider->valueAtX(mouse.x));
    applyFrameRate(false);
}

void OptionMenu::onRowReleased(const size_t /*row*/) {
    applyFrameRate(true);
}

void OptionMenu::layoutRows(const ui::MenuLayout& menuLayout,
                            const ui::RowText&    text) {
    layoutOptionRows(menuLayout, text,
                     { .aspectLabels     = aspectLabels,
                       .resolutionLabels = resolutionLabels,
                       .resolutionDots   = filteredResolutions.size() });
}

void OptionMenu::onFontSizeChanged() {
    for (size_t row = 0; row < optionRows.size(); row++) {
        if (auto* const list = listFor(optionRows[row].item); list != nullptr) {
            list->setFontSize(menuFontSize());
        }
    }
    frameRateSlider->setFontSize(menuFontSize());
}

void OptionMenu::onResized(const uint32_t width, const uint32_t height) {
    // A mode change lands here, so the rows follow the window. The OS can
    // clamp a window to the desktop work area; that size is in no list, and
    // following it would drop the row to the first 4:3 entry.
    if (isActive()) {
        const bool listed =
            std::ranges::any_of(availableResolutions, [&](const auto& res) {
                return res.width == width && res.height == height;
            });
        if (listed) {
            resetSelectionToCurrentState();
        } else {
            updateChangeStatus();
        }
    }
}

ui::SelectList* OptionMenu::listFor(const OptionMenuItem item) const {
    switch (item) {
        case OptionMenuItem::AspectRatio:
            return aspectRatioList.get();
        case OptionMenuItem::Resolution:
            return resolutionList.get();
        case OptionMenuItem::DisplayMode:
            return displayModeList.get();
        case OptionMenuItem::AntiAliasing:
            return antiAliasingList.get();
        case OptionMenuItem::ShadowQuality:
            return shadowQualityList.get();
        case OptionMenuItem::RenderScale:
            return renderScaleList.get();
        default:
            return nullptr;
    }
}

ui::Checkbox* OptionMenu::checkboxFor(const OptionMenuItem item) const {
    return checkboxes[static_cast<size_t>(item)].get();
}

bool OptionMenu::isChecked(const OptionMenuItem item) const {
    return checkboxFor(item)->isChecked();
}

// delta < 0 steps back, otherwise forward. No-op on non-cycling rows.
void OptionMenu::cycleList(const OptionMenuItem item, const int delta) {
    auto* const list = listFor(item);
    if (list == nullptr ||
        (item == OptionMenuItem::Resolution && filteredResolutions.empty())) {
        return;
    }

    if (!(delta < 0 ? list->selectPrev() : list->selectNext())) {
        return;
    }
    ui::playHoverClick();

    const auto index = static_cast<int>(list->getSelectedIndex());
    switch (item) {
        case OptionMenuItem::AspectRatio:
            // the new ratio takes its first resolution, applied like a
            // resolution change
            filterResolutions();
            if (!filteredResolutions.empty()) {
                applyResolution();
            }
            break;
        case OptionMenuItem::DisplayMode:
            applyDisplayMode();
            break;
        case OptionMenuItem::Resolution:
            applyResolution();
            break;
        case OptionMenuItem::ShadowQuality: {
            const auto quality = static_cast<ShadowQuality>(index);
            Maze::get().getMazeLayer()->setShadowQuality(quality);
            saveSetting("video.shadowQuality", static_cast<uint32_t>(quality));
            break;
        }
        case OptionMenuItem::RenderScale: {
            const auto percent = renderScaleSteps[static_cast<size_t>(index)];
            Maze::get().getMazeLayer()->setRenderScalePercent(percent);
            saveSetting("video.renderScalePercent", percent);
            break;
        }
        case OptionMenuItem::AntiAliasing: {
            const auto aaMode = static_cast<thread::AntiAliasing>(index);
            Maze::get().setAntiAliasing(aaMode);
            saveSetting("video.aa", static_cast<uint32_t>(aaMode));
            break;
        }
        default:
            break;
    }
    updateChangeStatus();
}

void OptionMenu::togglePending(const OptionMenuItem item) {
    auto* const box = checkboxFor(item);
    if (box == nullptr) {
        return;
    }
    box->toggle();
    const bool on = box->isChecked();

    // Vsync and the effects below apply on the spot and need no confirmation.
    switch (item) {
        case OptionMenuItem::VerticalSync:
            Maze::get().requestVerticalSync(on);
            sponge::core::Settings::set("video.vsync", on);
            break;
        case OptionMenuItem::FrameRateCap:
            Maze::get().setFrameRateCap(on ? frameRate() : 0);
            sponge::core::Settings::set(frameRateCapKey, on);
            break;
        case OptionMenuItem::AmbientOcclusion:
            Maze::get().getMazeLayer()->setSsaoEnabled(on);
            sponge::core::Settings::set("video.ssaoEnabled", on);
            break;
        case OptionMenuItem::Bloom:
            Maze::get().setBloomEnabled(on);
            sponge::core::Settings::set("video.bloomEnabled", on);
            break;
        case OptionMenuItem::SubsurfaceScattering:
            Maze::get().getMazeLayer()->setTranslucencyEnabled(on);
            sponge::core::Settings::set("video.translucencyEnabled", on);
            break;
        default:
            break;
    }
    sponge::core::Settings::save();

    updateChangeStatus();
}

uint32_t OptionMenu::frameRate() const {
    return minFrameRate + static_cast<uint32_t>(std::lround(
                              frameRateSlider->getValue() * frameRateSpan));
}

void OptionMenu::applyFrameRate(const bool save) {
    const auto fps = frameRate();
    frameRateSlider->setValueText(std::to_string(fps));
    if (isChecked(OptionMenuItem::FrameRateCap)) {
        Maze::get().setFrameRateCap(fps);
    }
    sponge::core::Settings::set(maxFrameRateKey, fps);
    if (save) {
        sponge::core::Settings::save();
    }
}

void OptionMenu::filterResolutions() {
    if (validAspectRatioFilters.empty()) {
        filteredResolutions.clear();
        resolutionList->setItems({});
        recalculateLayout();
        updateChangeStatus();
        return;
    }

    const auto& filter =
        validAspectRatioFilters[aspectRatioList->getSelectedIndex()];

    auto matchesFilter = [&](const auto& res) {
        return matchesAspectRatio(filter, res.width, res.height);
    };

    auto filtered = availableResolutions | std::views::filter(matchesFilter);
    filteredResolutions = std::vector(filtered.begin(), filtered.end());

    std::vector<std::string> resItems;
    resItems.reserve(filteredResolutions.size());
    for (const auto& res : filteredResolutions) {
        resItems.emplace_back(resolutionLabel(res));
    }
    resolutionList->setItems(std::move(resItems));

    recalculateLayout();
    updateChangeStatus();
    resolutionList->setSelectedIndex(currentResolutionIndex.value_or(0));
}

void OptionMenu::applyDisplayMode() {
    previousDisplayMode = Maze::get().getDisplayMode();
    Maze::get().setDisplayMode(static_cast<sponge::core::DisplayMode>(
        displayModeList->getSelectedIndex()));
    clearHoveredItems();
    Maze::get().getConfirmMenu()->show(
        displayChangeTitle, displayChangeMessage,
        [this](const ui::ConfirmResult result) {
            resolveDisplayChange(result);
        },
        confirmSeconds);
}

// A size cannot lock the player out, so it applies and saves with no prompt.
void OptionMenu::applyResolution() {
    const auto& res = filteredResolutions[resolutionList->getSelectedIndex()];
    Maze::get().setResolution(res.width, res.height);
    sponge::core::Settings::set("video.width", res.width);
    sponge::core::Settings::set("video.height", res.height);
    sponge::core::Settings::save();
}

void OptionMenu::resolveDisplayChange(const ui::ConfirmResult result) {
    if (result == ui::ConfirmResult::Pending) {
        return;
    }
    if (result == ui::ConfirmResult::Accepted) {
        saveSetting("video.displayMode",
                    static_cast<uint32_t>(Maze::get().getDisplayMode()));
    } else if (previousDisplayMode) {
        Maze::get().setDisplayMode(*previousDisplayMode);
    }
    previousDisplayMode.reset();

    resetSelectionToCurrentState();
}

void OptionMenu::syncPendingCheckboxState() {
    displayModeList->setSelectedIndex(
        static_cast<size_t>(Maze::get().getDisplayMode()));
    checkboxFor(OptionMenuItem::VerticalSync)
        ->setChecked(Maze::get().hasVerticalSync());
    // Settings holds the cap and its value; the slider keeps its own value
    // while the cap is off.
    checkboxFor(OptionMenuItem::FrameRateCap)
        ->setChecked(sponge::core::Settings::getBool(frameRateCapKey, true));
    frameRateSlider->setValue(frameRateToSlider(
        sponge::core::Settings::getUInt32(maxFrameRateKey, defaultFrameRate)));
    frameRateSlider->setValueText(std::to_string(frameRate()));
    checkboxFor(OptionMenuItem::AmbientOcclusion)
        ->setChecked(Maze::get().getMazeLayer()->settings().ssaoEnabled);
    checkboxFor(OptionMenuItem::Bloom)
        ->setChecked(Maze::get().isBloomEnabled());
    checkboxFor(OptionMenuItem::SubsurfaceScattering)
        ->setChecked(Maze::get().getMazeLayer()->isTranslucencyEnabled());

    antiAliasingList->setSelectedIndex(
        static_cast<size_t>(Maze::get().getAntiAliasing()));
    shadowQualityList->setSelectedIndex(
        static_cast<size_t>(Maze::get().getMazeLayer()->getShadowQuality()));
    renderScaleList->setSelectedIndex(
        renderScaleIndex(Maze::get().getMazeLayer()->getRenderScalePercent()));
}

void OptionMenu::updateChangeStatus() {
    // A borderless window has the desktop size, so the size rows are locked.
    const bool borderless =
        displayModeList->getSelectedIndex() ==
        static_cast<size_t>(sponge::core::DisplayMode::Borderless);
    aspectRatioList->setDisabled(borderless);
    resolutionList->setDisabled(borderless);
    frameRateSlider->setDisabled(!isChecked(OptionMenuItem::FrameRateCap));

    const auto window = Maze::get().getWindow();
    const auto curW   = window->getWidth();
    const auto curH   = window->getHeight();

    if (!validAspectRatioFilters.empty()) {
        const auto idx = findAspectRatioIndex(curW, curH);
        currentAspectRatioIndex =
            matchesAspectRatio(validAspectRatioFilters[idx], curW, curH) ?
                std::optional{ idx } :
                std::nullopt;
    } else {
        currentAspectRatioIndex = std::nullopt;
    }

    const auto it =
        std::ranges::find_if(filteredResolutions, [&](const auto& r) {
            return r.width == curW && r.height == curH;
        });
    currentResolutionIndex =
        it != filteredResolutions.end() ?
            std::optional{ static_cast<size_t>(
                std::distance(filteredResolutions.begin(), it)) } :
            std::nullopt;
}

void OptionMenu::resetSelectionToCurrentState() {
    syncPendingCheckboxState();

    const auto window        = Maze::get().getWindow();
    const auto currentWidth  = window->getWidth();
    const auto currentHeight = window->getHeight();

    aspectRatioList->setSelectedIndex(
        findAspectRatioIndex(currentWidth, currentHeight));

    filterResolutions();
}
}  // namespace game::layer::menu
