#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace sponge::gpu {

enum class ColorFormat : uint8_t {
    R16F,
    R32F,
    Rg16F,
    Rgb16F,
    Rgba16F,
    Rgba32F
};

enum class DepthFormat : uint8_t { None, D24 };

// The attachment formats of a render target. A pass does not need them. A
// backend that builds a pipeline from the shader, the state and the target
// does.
struct TargetFormats {
    static constexpr size_t maxColor = 4;

    std::array<ColorFormat, maxColor> color{};
    uint8_t                           colorCount = 0;
    DepthFormat                       depth      = DepthFormat::None;

    bool operator==(const TargetFormats&) const = default;
};

constexpr TargetFormats
    makeFormats(const std::initializer_list<ColorFormat> colors,
                const DepthFormat                        depth) {
    TargetFormats formats;
    for (const auto format : colors) {
        formats.color[formats.colorCount++] = format;
    }
    formats.depth = depth;
    return formats;
}

}  // namespace sponge::gpu
