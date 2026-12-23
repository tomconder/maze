#pragma once

#include "drawscene.hpp"
#include "gpumemory.hpp"

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace skeleton {

inline constexpr uint32_t targetSide   = 128;
inline constexpr size_t   texelBytes   = 4;
inline constexpr int      colorMargin  = 2;
inline constexpr VkFormat targetFormat = VK_FORMAT_R8G8B8A8_UNORM;

using Color = std::array<uint8_t, texelBytes>;

// A pixel to test. `row` counts from the bottom of the picture, so the same
// probe is valid for both render targets.
struct Probe {
    uint32_t x;
    uint32_t row;
    Color    expected;
    int      margin = colorMargin;
};

// Draws into an offscreen image of the given format and reads it back. Row 0
// of the result is the bottom of the picture for Offscreen and the top for
// Swapchain. The draws share one pass, in order. Depth is on when the first
// draw has it.
bool renderAndRead(VkDevice device, GpuMemory& memory,
                   std::span<const Draw> draws, RenderTarget target,
                   VkFormat format, size_t bytesPerTexel, VkPipelineCache cache,
                   std::vector<std::byte>& pixels);

// Renders the draws into an RGBA8 image in both targets and compares the
// probes. Logs one line for each target.
bool checkDraw(VkDevice device, GpuMemory& memory, std::span<const Draw> draws,
               std::string_view label, std::span<const Probe> probes,
               VkPipelineCache cache);

// One image layout transition for vkCmdPipelineBarrier2, all layers of one
// aspect.
VkImageMemoryBarrier2
    layoutBarrier(VkImage image, VkImageAspectFlags aspect, uint32_t layers,
                  VkImageLayout from, VkImageLayout to,
                  VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                  VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess);

// A half precision float, as an R16F or RG16F target stores it.
float halfToFloat(uint16_t bits);

// The nearest half to a float. Only for values in the normal range and zero.
uint16_t floatToHalf(float value);

// Swaps the second and third vertex of every triangle.
void reverseWinding(Draw& draw, size_t floatsPerVertex);

// One texture for every sampler and one buffer for every storage buffer a
// fragment stage declares, made from reflection. The textures are white 1x1
// (and as many layers as the view type needs), the buffers are zero.
struct DummyResources {
    std::map<std::string, Image>          images;
    std::map<std::string, Buffer>         buffers;
    std::map<std::string, TextureBinding> textures;
    std::map<std::string, const Buffer*>  bufferPointers;
};

DummyResources makeDummies(GpuMemory& memory, const ShaderModule& fragment,
                           VkSampler sampler);
void           destroyDummies(GpuMemory& memory, DummyResources& dummies);

}  // namespace skeleton
