#pragma once

#include "render/draw/drawlist.hpp"
#include "render/draw/quad.hpp"

#include <yoga/Yoga.h>

#include <memory>

namespace game::ui {

class Checkbox {
public:
    Checkbox();

    // The row is a label that takes the free width, then the box, which
    // layoutCheckbox() builds and sizes. The caller draws the label: part 0 of
    // the row.
    void attach(YGNodeRef row);

    // y is where the row starts; the rows scroll and the nodes do not.
    void onUpdate(sponge::render::DrawList& list, float y, bool checked);

    bool isInside(float mouseX, float mouseY, float y) const;

private:
    YGNodeRef rowNode = nullptr;

    std::unique_ptr<sponge::render::Quad> quad;
};

}  // namespace game::ui
