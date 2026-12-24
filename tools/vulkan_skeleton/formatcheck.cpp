#include "formatcheck.hpp"

#include "rendercheck.hpp"
#include "samples.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <string_view>

namespace skeleton {

namespace {

constexpr VkFormatFeatureFlags targetFeatures =
    VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
    VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
    VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
    VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
    VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
constexpr VkFormatFeatureFlags textureFeatures =
    VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
    VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
    VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
constexpr VkFormatFeatureFlags depthFeatures =
    VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;

enum class Need {
    Required,  // The game cannot run without it.
    Optional,  // A replacement exists.
};

struct FormatRow {
    std::string_view     glName;  // what the GL renderer asks for
    VkFormat             format;
    VkFormatFeatureFlags features;
    Need                 need;
    std::string_view     replacement;
};

constexpr std::array<FormatRow, 14> formatRows{ {
    { "R16F target", VK_FORMAT_R16_SFLOAT, targetFeatures, Need::Required, "" },
    { "RG16F target", VK_FORMAT_R16G16_SFLOAT, targetFeatures, Need::Required,
      "" },
    { "RGB16F target", VK_FORMAT_R16G16B16_SFLOAT, targetFeatures,
      Need::Optional, "RGBA16F" },
    { "RGBA16F target", VK_FORMAT_R16G16B16A16_SFLOAT, targetFeatures,
      Need::Required, "" },
    { "RGBA32F target", VK_FORMAT_R32G32B32A32_SFLOAT, targetFeatures,
      Need::Required, "" },
    { "RGBA8 texture", VK_FORMAT_R8G8B8A8_UNORM, textureFeatures,
      Need::Required, "" },
    { "RGB8 texture", VK_FORMAT_R8G8B8_UNORM, textureFeatures, Need::Optional,
      "RGBA8" },
    { "RGBA16F texture", VK_FORMAT_R16G16B16A16_SFLOAT, textureFeatures,
      Need::Required, "" },
    { "BC5 texture", VK_FORMAT_BC5_UNORM_BLOCK, textureFeatures, Need::Required,
      "" },
    { "BC7 texture", VK_FORMAT_BC7_UNORM_BLOCK, textureFeatures, Need::Required,
      "" },
    { "D24 depth", VK_FORMAT_X8_D24_UNORM_PACK32, depthFeatures, Need::Optional,
      "D32F" },
    { "D24S8 depth", VK_FORMAT_D24_UNORM_S8_UINT, depthFeatures, Need::Optional,
      "D32F" },
    { "D32F depth", VK_FORMAT_D32_SFLOAT, depthFeatures, Need::Required, "" },
    { "RGBA8 sRGB texture", VK_FORMAT_R8G8B8A8_SRGB, textureFeatures,
      Need::Optional, "RGBA8" },
} };

bool checkSupportTable(VkPhysicalDevice physical) {
    bool ok = true;
    for (const FormatRow& row : formatRows) {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(physical, row.format, &properties);
        const bool supported =
            (properties.optimalTilingFeatures & row.features) == row.features;
        if (supported) {
            spdlog::info("Format {}: supported", row.glName);
            continue;
        }
        if (row.need == Need::Required) {
            spdlog::error("Format {}: MISSING (features {:#x}, needs {:#x})",
                          row.glName, properties.optimalTilingFeatures,
                          row.features);
            ok = false;
            continue;
        }
        spdlog::info("Format {}: not supported, use {}", row.glName,
                     row.replacement);
    }
    return ok;
}

// The shadow maps are image arrays that the renderer draws into layer by
// layer: 8 point lights with 6 faces of 512 in R16F, and 4 cascades of RGBA32F.
bool checkArrays(VkPhysicalDevice physical) {
    constexpr uint32_t          pointLights = 8;
    constexpr uint32_t          cubeFaces   = 6;
    constexpr uint32_t          faceSize    = 512;
    constexpr uint32_t          cascades    = 4;
    constexpr uint32_t          cascadeSide = 4096;
    constexpr VkImageUsageFlags usage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

    auto query = [&](VkFormat format, VkImageCreateFlags flags, uint32_t side,
                     uint32_t layers) {
        VkImageFormatProperties properties{};
        const VkResult result = vkGetPhysicalDeviceImageFormatProperties(
            physical, format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage,
            flags, &properties);
        return result == VK_SUCCESS && properties.maxArrayLayers >= layers &&
               properties.maxExtent.width >= side;
    };
    const bool cubes =
        query(VK_FORMAT_R16_SFLOAT, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT,
              faceSize, pointLights * cubeFaces);
    const bool moments =
        query(VK_FORMAT_R32G32B32A32_SFLOAT, 0, cascadeSide, cascades);
    spdlog::info("Array formats: point shadow cube array {}, cascade array {}",
                 cubes ? "supported" : "MISSING",
                 moments ? "supported" : "MISSING");
    return cubes && moments;
}

struct HdrFormat {
    std::string_view name;
    VkFormat         format;
    size_t           channels;
    size_t           bytesPerChannel;
};

// A value above 1, one that a UNORM target would clamp.
constexpr std::array<float, 4> hdrColor = { 4.F, 0.5F, 0.25F, 1.F };

bool checkHdrTargets(VkDevice device, GpuMemory& memory,
                     const std::vector<ShaderModule>& shaders,
                     VkPipelineCache                  cache) {
    constexpr std::array<HdrFormat, 4> formats{ {
        { "R16F", VK_FORMAT_R16_SFLOAT, 1, 2 },
        { "RG16F", VK_FORMAT_R16G16_SFLOAT, 2, 2 },
        { "RGBA16F", VK_FORMAT_R16G16B16A16_SFLOAT, 4, 2 },
        { "RGBA32F", VK_FORMAT_R32G32B32A32_SFLOAT, 4, 4 },
    } };
    constexpr uint32_t                 probeX   = 64;
    constexpr uint32_t                 probeRow = 25;
    const VkExtent2D                   extent{ targetSide, targetSide };
    const auto quad = quadDraw(shaders, extent, hdrColor);
    if (!quad) {
        spdlog::error("quad shaders are not in the pack");
        return false;
    }

    bool ok = true;
    for (const HdrFormat& format : formats) {
        const size_t           texel = format.channels * format.bytesPerChannel;
        std::vector<std::byte> pixels;
        bool passed = renderAndRead(device, memory, std::span(&*quad, 1),
                                    RenderTarget::Offscreen, format.format,
                                    texel, cache, pixels);
        for (size_t channel = 0; passed && channel < format.channels;
             channel++) {
            const size_t at =
                (static_cast<size_t>(probeRow) * targetSide + probeX) * texel +
                channel * format.bytesPerChannel;
            float actual = 0.F;
            if (format.bytesPerChannel == 2) {
                uint16_t bits = 0;
                std::memcpy(&bits, &pixels[at], sizeof(bits));
                actual = halfToFloat(bits);
            } else {
                std::memcpy(&actual, &pixels[at], sizeof(actual));
            }
            if (actual != hdrColor[channel]) {
                spdlog::warn("{} channel {} is {}, expected {}", format.name,
                             channel, actual, hdrColor[channel]);
                passed = false;
            }
        }
        spdlog::info("Format check: {} target holds {} {}", format.name,
                     hdrColor[0], passed ? "ok" : "FAILED");
        ok = ok && passed;
    }
    return ok;
}

// Writes `count` bits of `value`, least significant bit first, as BC7 does.
class BitWriter {
public:
    void write(uint32_t value, uint32_t count) {
        for (uint32_t bit = 0; bit < count; bit++) {
            if (((value >> bit) & 1U) != 0) {
                bytes_[position_ / 8] |=
                    static_cast<uint8_t>(1U << (position_ % 8));
            }
            position_++;
        }
    }
    [[nodiscard]] const std::array<uint8_t, 16>& bytes() const {
        return bytes_;
    }

private:
    std::array<uint8_t, 16> bytes_{};
    size_t                  position_ = 0;
};

// One 4x4 block that decodes to the same colour in every texel.
std::array<uint8_t, 16> bc7Block(const std::array<uint8_t, 4>& rgba7) {
    constexpr uint32_t mode6   = 1U << 6;  // six zero bits, then a one
    constexpr uint32_t pBit    = 1;
    constexpr uint32_t indices = 63;
    BitWriter          writer;
    writer.write(mode6, 7);
    for (const uint8_t channel : rgba7) {  // endpoint 0 and 1 of each channel
        writer.write(channel, 7);
        writer.write(channel, 7);
    }
    writer.write(pBit, 1);
    writer.write(pBit, 1);
    writer.write(0, indices);  // every texel takes endpoint 0
    return writer.bytes();
}

bool checkCompressedTextures(VkDevice device, GpuMemory& memory,
                             const std::vector<ShaderModule>& shaders,
                             VkPipelineCache                  cache) {
    VkSamplerCreateInfo samplerInfo{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    samplerInfo.magFilter    = VK_FILTER_NEAREST;
    samplerInfo.minFilter    = VK_FILTER_NEAREST;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler        = VK_NULL_HANDLE;
    vkCreateSampler(device, &samplerInfo, nullptr, &sampler);

    // BC5 is two BC4 blocks. With all indices 0 each decodes to its first
    // endpoint, here 200 for red and 100 for green.
    constexpr std::array<uint8_t, 16> bc5Block = { 200, 0, 0, 0, 0, 0, 0, 0,
                                                   100, 0, 0, 0, 0, 0, 0, 0 };
    // BC7 mode 6 with 7 bit endpoints and a p bit of 1 decodes to
    // (value << 1) | 1 in each channel.
    const auto bc7 = bc7Block({ 100, 50, 25, 127 });

    struct Case {
        std::string_view         name;
        VkFormat                 format;
        std::span<const uint8_t> block;
        Color                    expected;
    };
    const std::array<Case, 2> cases{ {
        { "BC5", VK_FORMAT_BC5_UNORM_BLOCK, bc5Block, { 200, 100, 0, 255 } },
        { "BC7", VK_FORMAT_BC7_UNORM_BLOCK, bc7, { 201, 101, 51, 255 } },
    } };

    constexpr int      exact     = 0;  // block decoding is exact
    constexpr uint32_t blockSide = 4;
    const VkExtent2D   extent{ targetSide, targetSide };
    bool               ok = true;
    for (const Case& test : cases) {
        Image texture =
            memory.createImage({ blockSide, blockSide }, test.format, 1,
                               VK_IMAGE_VIEW_TYPE_2D, ImageUse::Texture);
        memory.upload(texture, std::as_bytes(test.block));
        const auto sprite = spriteDraw(shaders, extent, texture, sampler);
        bool       passed = sprite.has_value();
        if (passed) {
            const std::array<Probe, 3> probes{ {
                { 30, 12, test.expected, exact },
                { 100, 38, test.expected, exact },
                { 64, 102, { 0, 0, 0, 0 } },
            } };
            passed = checkDraw(device, memory, std::span(&*sprite, 1),
                               test.name, probes, cache);
        }
        ok = ok && passed;
        memory.destroy(texture);
    }
    vkDestroySampler(device, sampler, nullptr);
    return ok;
}

}  // namespace

bool checkFormats(VkPhysicalDevice physical, VkDevice device, GpuMemory& memory,
                  const std::vector<ShaderModule>& shaders,
                  VkPipelineCache                  cache) {
    bool ok = checkSupportTable(physical);
    ok      = checkArrays(physical) && ok;
    if (shaders.empty()) {
        return ok;
    }
    ok = checkHdrTargets(device, memory, shaders, cache) && ok;
    ok = checkCompressedTextures(device, memory, shaders, cache) && ok;
    return ok;
}

}  // namespace skeleton
