#include "capture/fontmetrics.hpp"

#include "asset/assetfiles.hpp"

#include <cmath>
#include <span>

namespace game::capture {

FontMetrics::FontMetrics(const std::string_view assetName) {
    std::string              error;
    const auto               bytes = sponge::asset::read(assetName, error);
    std::span<const uint8_t> atlas;
    font = sponge::asset::font::read(bytes, atlas, error);
}

uint32_t FontMetrics::length(const std::string_view text, const uint32_t size,
                             const bool tabularFigures) {
    const auto* baked = sponge::asset::font::sizeOf(font, size);
    if (baked == nullptr) {
        return 0;
    }

    sponge::asset::font::shape(font, *baked, text, tabularFigures, shaped);
    float penX = 0.F;
    for (const auto& glyph : shaped) {
        penX += glyph.xAdvance;
    }
    return static_cast<uint32_t>(std::lround(penX));
}

uint32_t FontMetrics::height(const uint32_t size) const {
    const auto* baked = sponge::asset::font::sizeOf(font, size);
    return baked != nullptr ? static_cast<uint32_t>(baked->lineHeight) : size;
}

ui::TextMeasure FontMetrics::measure() {
    return [this](const std::string_view text, const uint32_t size,
                  const bool tabularFigures) {
        return ui::TextSize{ static_cast<float>(
                                 length(text, size, tabularFigures)),
                             static_cast<float>(height(size)) };
    };
}

}  // namespace game::capture
