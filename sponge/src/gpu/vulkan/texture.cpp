#include "gpu/texture.hpp"

#include "asset/assetfiles.hpp"
#include "asset/format/ktx2.hpp"
#include "gpu/commands.hpp"
#include "gpu/deletionqueue.hpp"
#include "gpu/vulkan/images.hpp"
#include "logging/log.hpp"

#include <cassert>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace {

constexpr uint32_t rgbBytes  = 3;
constexpr uint32_t rgbaBytes = 4;
constexpr uint8_t  opaque    = 255;

// A device does not have to sample a 3 byte format, so the pixels get an alpha
// channel.
std::vector<uint8_t> expandToRgba(const std::span<const uint8_t> rgb) {
    std::vector<uint8_t> rgba;
    rgba.reserve(rgb.size() / rgbBytes * rgbaBytes);
    for (std::size_t i = 0; i + rgbBytes <= rgb.size(); i += rgbBytes) {
        rgba.push_back(rgb[i]);
        rgba.push_back(rgb[i + 1]);
        rgba.push_back(rgb[i + 2]);
        rgba.push_back(opaque);
    }
    return rgba;
}

VkFormat vkFormatOf(const sponge::asset::ktx2::Format format) {
    namespace ktx2 = sponge::asset::ktx2;
    switch (format) {
        case ktx2::formatR8G8B8Unorm:
        case ktx2::formatR8G8B8A8Unorm:
            return VK_FORMAT_R8G8B8A8_UNORM;
        case ktx2::formatR16G16B16A16Sfloat:
            return VK_FORMAT_R16G16B16A16_SFLOAT;
        case ktx2::formatBc5Unorm:
            return VK_FORMAT_BC5_UNORM_BLOCK;
        case ktx2::formatBc7Unorm:
            return VK_FORMAT_BC7_UNORM_BLOCK;
        default:
            return VK_FORMAT_UNDEFINED;
    }
}

VkSamplerAddressMode addressModeOf(const sponge::gpu::TextureWrap wrap) {
    switch (wrap) {
        case sponge::gpu::TextureWrap::MirroredRepeat:
            return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        case sponge::gpu::TextureWrap::ClampToEdge:
            return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        case sponge::gpu::TextureWrap::Repeat:
            break;
    }
    return VK_SAMPLER_ADDRESS_MODE_REPEAT;
}

}  // namespace

namespace sponge::gpu {

Texture::Texture(const TextureCreateInfo& createInfo) {
    if (!createInfo.ktx2.empty()) {
        SPONGE_GPU_INFO("Loading baked texture: [{}]", createInfo.name);
        loadFromKtx2(createInfo.ktx2, createInfo.loadFlag, createInfo.wrapS,
                     createInfo.wrapT);
    } else if (!createInfo.path.empty()) {
        SPONGE_GPU_INFO("Loading texture file: [{}, {}]", createInfo.name,
                        createInfo.path);
        loadFromFile(createInfo.path, createInfo.loadFlag);
    } else {
        SPONGE_GPU_ERROR("Unable to create texture");
    }
}

Texture::~Texture() {
    destroyLater(ObjectKind::Texture, id);
}

void Texture::loadFromFile(const std::string& assetName, const uint8_t flag) {
    assert(!assetName.empty());

    std::string error;
    const auto  bytes = sponge::asset::read(assetName, error);
    if (!error.empty()) {
        SPONGE_GPU_ERROR("Unable to read texture: {}", error);
        return;
    }

    loadFromKtx2(bytes, flag, TextureWrap::Repeat, TextureWrap::Repeat);
}

void Texture::loadFromKtx2(const std::span<const uint8_t> bytes,
                           const uint8_t flag, const TextureWrap wrapS,
                           const TextureWrap wrapT) {
    std::string error;
    const auto  image = sponge::asset::ktx2::read(bytes, error);
    if (image.levels.empty()) {
        SPONGE_GPU_ERROR("{}", error);
        return;
    }

    const VkFormat format = vkFormatOf(image.format);
    if (format == VK_FORMAT_UNDEFINED) {
        SPONGE_GPU_ERROR("Unsupported KTX2 format {}",
                         static_cast<uint32_t>(image.format));
        return;
    }

    const bool expand = image.format == sponge::asset::ktx2::formatR8G8B8Unorm;
    std::vector<std::vector<uint8_t>> expanded;
    std::vector<vulkan::LevelData>    levels;
    expanded.reserve(image.levels.size());
    for (const auto& source : image.levels) {
        auto data = source.bytes;
        if (expand) {
            expanded.push_back(expandToRgba(source.bytes));
            data = expanded.back();
        }
        levels.push_back({ data, source.width, source.height });
    }

    // The file decides the mip chain. A pixelated texture uses level 0 only.
    const auto pixelated = (flag & Pixelated) == Pixelated;
    id                   = vulkan::createTexture2D(
        format, levels,
        pixelated ? vulkan::Filtering::Exact : vulkan::Filtering::Smooth,
        { addressModeOf(wrapS), addressModeOf(wrapT) });
    if (id != 0) {
        width  = image.width;
        height = image.height;
    }
}

void Texture::bind(const uint8_t unit) const {
    bindTexture(unit, handle());
}

}  // namespace sponge::gpu
