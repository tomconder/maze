#include "ui/slider.hpp"

#include <fmt/format.h>
#include <yoga/Yoga.h>

#include "input/gameaction.hpp"
#include "ui/rowlayout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace game::ui {

namespace {
constexpr float            disabledBrightness = 0.4F;
constexpr std::string_view leftArrowText      = "< ";
constexpr std::string_view rightArrowText     = " >";

// Pixels at the 32 px menu font; the slider scales them with its font size.
constexpr float handleRadius      = 15.F;
constexpr float handleBorderWidth = 2.F;

constexpr glm::vec4 trackColor{ 1.F, 1.F, 1.F, 0.15F };
constexpr glm::vec4 fillColor{ 1.F, 0.84F, 0.2F, 1.F };
constexpr glm::vec4 handleColor{ 1.F, 1.F, 1.F, 1.F };
constexpr glm::vec4 handleBorderColor{ 0.F, 0.F, 0.F, 0.4F };
}  // namespace

Slider::Slider(const SliderCreateInfo& createInfo) :
    font(createInfo.font),
    fontSize(createInfo.fontSize),
    textColor(createInfo.textColor),
    arrowDisabledColor(createInfo.arrowDisabledColor),
    quad(std::make_unique<sponge::render::Quad>()) {}

float Slider::getValue() const {
    return value;
}

void Slider::setValue(const float newValue) {
    value = std::clamp(newValue, 0.F, 1.F);
}

bool Slider::step(const float delta) {
    const float newValue = std::clamp(value + delta, 0.F, 1.F);
    const bool  changed  = newValue != value;
    value                = newValue;
    return changed;
}

bool Slider::stepFromKeys(const sponge::input::InputSnapshot& input,
                          const float                         stepSize) {
    using sponge::input::GameAction;
    bool changed = false;
    if (input.isActive(GameAction::MenuLeft)) {
        changed = step(-stepSize);
    }
    if (input.isActive(GameAction::MenuRight)) {
        changed = step(stepSize) || changed;
    }
    return changed;
}

SliderPress Slider::press(const float mouseX, const float stepSize) {
    if (isInsideTrack(mouseX)) {
        setValue(valueAtX(mouseX));
        return SliderPress::Dragged;
    }
    const auto arrow = arrowAt(mouseX);
    if (arrow != 0 && step(static_cast<float>(arrow) * stepSize)) {
        return SliderPress::Stepped;
    }
    return SliderPress::None;
}

void Slider::setValueText(std::string text) {
    valueText = std::move(text);
}

void Slider::setDisabled(const bool isDisabled) {
    disabled = isDisabled;
}

void Slider::setFontSize(const uint32_t size) {
    fontSize = size;
}

void Slider::attach(const YGNodeRef row) {
    rowNode = row;
}

void Slider::onUpdate(sponge::render::DrawList& list, const float y,
                      const std::string_view label) {
    const auto part = [&](const int index) {
        return partRect(rowNode, index, y);
    };
    const auto labelRect      = part(labelPart);
    const auto leftArrowRect  = part(sliderparts::leftArrow);
    const auto track          = part(sliderparts::track);
    const auto rightArrowRect = part(sliderparts::rightArrow);
    const auto valueRect      = part(sliderparts::value);

    const float trackW  = track.width;
    const float trackH  = track.height;
    const float radius  = handleRadius * scale();
    const float tStartX = track.x;
    const float trackY  = track.y;

    // Disabled: everything drawn with a fraction of its brightness.
    const float dim   = disabled ? disabledBrightness : 1.F;
    const auto  faded = [dim](glm::vec4 color) {
        return glm::vec4(glm::vec3(color) * dim, color.a);
    };

    list.quad(*quad, { tStartX, trackY }, { tStartX + trackW, trackY + trackH },
              faded(trackColor), trackH / 2.F);

    const float fillWidth = trackW * value;
    if (fillWidth > 0.F) {
        list.quad(*quad, { tStartX, trackY },
                  { tStartX + fillWidth, trackY + trackH }, faded(fillColor),
                  trackH / 2.F);
    }

    const float handleCenterX = tStartX + fillWidth;
    const float handleCenterY = trackY + trackH / 2.F;
    list.quad(*quad, { handleCenterX - radius, handleCenterY - radius },
              { handleCenterX + radius, handleCenterY + radius },
              faded(handleColor), radius, handleBorderWidth * scale(),
              faded(handleBorderColor));

    const auto& color = disabled ? arrowDisabledColor : textColor;
    list.text(*font, fontSize, label, { labelRect.x, labelRect.y }, color);
    list.text(*font, fontSize, leftArrowText,
              { leftArrowRect.x, leftArrowRect.y },
              !disabled && value > 0.F ? textColor : arrowDisabledColor);
    list.text(*font, fontSize, rightArrowText,
              { rightArrowRect.x, rightArrowRect.y },
              !disabled && value < 1.F ? textColor : arrowDisabledColor);

    const auto valueStr =
        valueText.empty() ?
            fmt::format("{}%", static_cast<int>(std::lround(value * 100.F))) :
            valueText;
    list.text(*font, fontSize, valueStr, { valueRect.x, valueRect.y }, color,
              true);
}

bool Slider::isInsideTrack(const float mouseX) const {
    const auto  track  = nodeRect(YGNodeGetChild(rowNode, sliderparts::track));
    const float radius = handleRadius * scale();
    return mouseX >= track.x - radius &&
           mouseX <= track.x + track.width + radius;
}

float Slider::valueAtX(const float mouseX) const {
    const auto track = nodeRect(YGNodeGetChild(rowNode, sliderparts::track));
    return std::clamp((mouseX - track.x) / track.width, 0.F, 1.F);
}

int Slider::arrowAt(const float mouseX) const {
    const auto left = nodeRect(YGNodeGetChild(rowNode, sliderparts::leftArrow));
    const auto track = nodeRect(YGNodeGetChild(rowNode, sliderparts::track));
    const auto right =
        nodeRect(YGNodeGetChild(rowNode, sliderparts::rightArrow));
    const auto valueRect =
        nodeRect(YGNodeGetChild(rowNode, sliderparts::value));
    if (mouseX >= left.x && mouseX < track.x) {
        return -1;
    }
    if (mouseX >= right.x && mouseX < valueRect.x) {
        return 1;
    }
    return 0;
}

}  // namespace game::ui
