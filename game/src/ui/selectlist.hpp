#pragma once

#include "render/draw/bitmapfont.hpp"
#include "render/draw/drawlist.hpp"
#include "render/draw/quad.hpp"

#include <yoga/Yoga.h>

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace game::ui {

struct SelectListCreateInfo {
    std::shared_ptr<sponge::render::BitmapFont> font;
    uint32_t                                    fontSize;
    glm::vec3                                   textColor;
    glm::vec3                                   arrowDisabledColor;
    // fixed-width digits for the selected value; see font::shape()
    bool tabularFigures = false;
};

// A value picked from a list, drawn as "label < value >". The parts are Yoga
// nodes in the row the list is attached to: the label takes the free width,
// then the left arrow, the value (a fixed width, so the arrows stay put) and
// the right arrow. The value part holds the value text and, under it, a strip
// of dots, one per item. layoutSelect() builds and sizes them. The row must be
// laid out before the list draws or hit-tests.
class SelectList {
public:
    explicit SelectList(const SelectListCreateInfo& createInfo);

    // The row node, which lives in the layer's layout.
    void attach(YGNodeRef row);

    void setItems(std::vector<std::string> newItems);
    void setFontSize(uint32_t size);

    size_t getSelectedIndex() const;
    void   setSelectedIndex(size_t index);

    // A disabled list is drawn grey and ignores cycling.
    void setDisabled(bool value);

    bool selectPrev();
    bool selectNext();

    std::string_view getValue() const;
    bool             hasLeft() const;
    bool             hasRight() const;

    // y is the top of the row as drawn, which differs from the row node when
    // the rows scroll.
    void onUpdate(sponge::render::DrawList& list, float y,
                  std::string_view label);

    // One dot per item under the value: the selected item is lit, and so is
    // the applied one, which can differ.
    void setAppliedIndex(std::optional<size_t> index);

    bool isInsideLeft(float mouseX) const;
    bool isInsideRight(float mouseX) const;

private:
    std::shared_ptr<sponge::render::BitmapFont> font;
    uint32_t                                    fontSize;
    glm::vec3                                   textColor;
    glm::vec3                                   arrowDisabledColor;
    bool                                        tabularFigures;
    bool                                        disabled = false;

    std::vector<std::string> items;
    size_t                   selectedIndex = 0;

    YGNodeRef rowNode = nullptr;

    std::optional<size_t> appliedIndex;

    std::unique_ptr<sponge::render::Quad> quad;

    void renderDots(sponge::render::DrawList& list, float y) const;
};

}  // namespace game::ui
