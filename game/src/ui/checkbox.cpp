#include "ui/checkbox.hpp"

#include "ui/rowlayout.hpp"
#include "ui/rowparts.hpp"

#include <glm/glm.hpp>

#include <memory>

namespace game::ui {

namespace {
constexpr int boxPart = checkboxparts::box;

constexpr float     cornerRadius = 4.F;
constexpr float     borderWidth  = 2.F;
constexpr glm::vec4 checkedFill{ 0.0F, 0.85F, 0.4F, 1.0F };
constexpr glm::vec4 checkedBorder{ 0.85F, 0.85F, 0.85F, 1.0F };
constexpr glm::vec4 uncheckedFill{ 0.08F, 0.08F, 0.08F, 1.0F };
constexpr glm::vec4 uncheckedBorder{ 0.5F, 0.5F, 0.5F, 1.0F };
}  // namespace

Checkbox::Checkbox() : quad(std::make_unique<sponge::render::Quad>()) {}

void Checkbox::attach(const YGNodeRef row) {
    rowNode = row;
}

void Checkbox::onUpdate(sponge::render::DrawList& list, const float y,
                        const bool checked) {
    const auto box = partRect(rowNode, boxPart, y);
    list.quad(*quad, { box.x, box.y },
              { box.x + box.width, box.y + box.height },
              checked ? checkedFill : uncheckedFill, cornerRadius, borderWidth,
              checked ? checkedBorder : uncheckedBorder);
}

bool Checkbox::isInside(const float mouseX, const float mouseY,
                        const float y) const {
    const auto box = partRect(rowNode, boxPart, y);
    return mouseX >= box.x && mouseX <= box.x + box.width && mouseY >= box.y &&
           mouseY <= box.y + box.height;
}

}  // namespace game::ui
