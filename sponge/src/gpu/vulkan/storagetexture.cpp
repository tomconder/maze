#include "gpu/storagetexture.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/vulkan/images.hpp"

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>

namespace sponge::gpu {

namespace {

// The floats per texel of the data a TilingTexture takes.
uint32_t channelsOf(const ColorFormat format) {
    switch (format) {
        case ColorFormat::R16F:
        case ColorFormat::R32F:
            return 1;
        case ColorFormat::Rg16F:
            return 2;
        case ColorFormat::Rgb16F:
            return 3;
        case ColorFormat::Rgba16F:
        case ColorFormat::Rgba32F:
            return 4;
    }
    return 4;
}

// The texels of the image, in its own format. A three channel format is stored
// with a fourth channel of 1.
std::vector<uint8_t> texelBytes(const ColorFormat format, const uint32_t texels,
                                const float* data) {
    constexpr uint32_t storedChannels = 4;
    const uint32_t     channels       = channelsOf(format);
    const uint32_t     stored =
        format == ColorFormat::Rgb16F ? storedChannels : channels;

    std::vector<uint8_t> bytes;
    if (format == ColorFormat::Rgba32F || format == ColorFormat::R32F) {
        bytes.resize(static_cast<size_t>(texels) * channels * sizeof(float));
        std::memcpy(bytes.data(), data, bytes.size());
        return bytes;
    }
    bytes.resize(static_cast<size_t>(texels) * stored * sizeof(uint16_t));
    auto* half = reinterpret_cast<uint16_t*>(bytes.data());
    for (uint32_t texel = 0; texel < texels; texel++) {
        for (uint32_t channel = 0; channel < stored; channel++) {
            const float value =
                channel < channels ? data[texel * channels + channel] : 1.F;
            half[texel * stored + channel] = glm::packHalf1x16(value);
        }
    }
    return bytes;
}

}  // namespace

StorageTexture::StorageTexture(const uint32_t width, const uint32_t height,
                               const ColorFormat format) :
    id(vulkan::createLayeredImage({
        .format   = vulkan::vkColorFormat(format),
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .width    = std::max(width, 1U),
        .height   = std::max(height, 1U),
        .sampler = { .filter = format == ColorFormat::R32F ? VK_FILTER_NEAREST :
                                                             VK_FILTER_LINEAR },
        .extraUsage = VK_IMAGE_USAGE_STORAGE_BIT,
    })) {}

StorageTexture::~StorageTexture() {
    destroyLater(ObjectKind::Texture, id);
}

StorageTexture::StorageTexture(StorageTexture&& other) noexcept :
    id(std::exchange(other.id, 0)) {}

TilingTexture::TilingTexture(const uint32_t width, const uint32_t height,
                             const ColorFormat format, const float* data) {
    const auto              bytes = texelBytes(format, width * height, data);
    const vulkan::LevelData level{ bytes, width, height };
    id = vulkan::createTexture2D(vulkan::vkColorFormat(format),
                                 std::span(&level, 1),
                                 vulkan::Filtering::Tiling);
}

TilingTexture::~TilingTexture() {
    destroyLater(ObjectKind::Texture, id);
}

}  // namespace sponge::gpu
