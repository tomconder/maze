#pragma once

// The Vulkan images behind the opaque ids of gpu::Texture and the other
// textures. Only gpu/vulkan includes this header.

#include "gpu/format.hpp"
#include "gpu/vulkan/vulkan.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace sponge::gpu::vulkan {

struct Image {
    VkImage            handle     = VK_NULL_HANDLE;
    VmaAllocation      allocation = VK_NULL_HANDLE;
    VkImageView        view       = VK_NULL_HANDLE;
    VkSampler          sampler    = VK_NULL_HANDLE;
    VkFormat           format     = VK_FORMAT_UNDEFINED;
    VkImageAspectFlags aspect     = VK_IMAGE_ASPECT_COLOR_BIT;
    // The layout the last recorded command left it in. A queue runs the
    // commands in the order they are recorded.
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    uint32_t      width  = 0;
    uint32_t      height = 0;
    uint32_t      levels = 1;
    uint32_t      layers = 1;
    // Not 0: this entry is a view of one level and layer of that image. It
    // shares the image, the sampler and the layout of the parent.
    uint32_t parent = 0;
    // For a view: the level and layer of the parent that it shows.
    uint32_t baseLevel = 0;
    uint32_t baseLayer = 0;
};

enum class Filtering : uint8_t {
    // Linear, with the mip chain if the image has one. Repeats.
    Smooth,
    // Nearest, clamped, level 0 only.
    Exact,
    // Nearest, repeats, level 0 only.
    Tiling
};

// The pixels of one mip level, tightly packed.
struct LevelData {
    std::span<const uint8_t> bytes;
    uint32_t                 width  = 0;
    uint32_t                 height = 0;
};

// What a sample outside 0 to 1 reads, per axis. Only Filtering::Smooth uses it:
// the other two fix their own.
struct AddressModes {
    VkSamplerAddressMode u = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    VkSamplerAddressMode v = VK_SAMPLER_ADDRESS_MODE_REPEAT;
};

// Makes a sampled 2D image and fills every level. Returns an id above 0, or 0.
// The call waits for the GPU: a stopgap. Any thread may call it.
uint32_t createTexture2D(VkFormat format, std::span<const LevelData> levels,
                         Filtering filtering, const AddressModes& address = {});

// The images of one render target.
struct Framebuffer {
    std::vector<uint32_t> colors;
    uint32_t              depth = 0;
};

// How a shader reads an image.
struct SamplerSpec {
    VkFilter             filter  = VK_FILTER_LINEAR;
    VkSamplerAddressMode address = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
};

struct LayeredInfo {
    VkFormat        format   = VK_FORMAT_UNDEFINED;
    VkImageViewType viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    uint32_t        width    = 0;
    uint32_t        height   = 0;
    uint32_t        levels   = 1;
    uint32_t        layers   = 1;
    SamplerSpec     sampler;
    // Usage flags in addition to the ones every layered image has.
    VkImageUsageFlags extraUsage = 0;
};

// Makes a colour image with levels and layers that a pass draws into and a
// shader samples with the view type. It rests in the shader read layout.
// Returns an id above 0, or 0. Any thread may call it.
uint32_t createLayeredImage(const LayeredInfo& info);

// The entry for one level and layer of an image, as a 2D view that a pass
// draws into or a shader samples. The same call returns the same id. It goes
// when the image goes. Returns 0 when there is no such image.
uint32_t createLayerView(uint32_t parent, uint32_t level, uint32_t layer);

// Sets the layout the table holds for an image, after a command that moved
// the whole image there without a call to transition().
void markLayout(uint32_t id, VkImageLayout layout);

// Replaces the images of a framebuffer.
void updateFramebuffer(uint32_t id, const Framebuffer& framebuffer);

// Frees every image that is left. Call it before the allocator goes.
void destroyAllImages();

enum class AttachmentKind : uint8_t { Color, Depth };

// Makes an image a pass draws into and a shader samples. It rests in the shader
// read layout. Returns an id above 0, or 0. Any thread may call it.
uint32_t createAttachment(AttachmentKind kind, VkFormat format, uint32_t width,
                          uint32_t  height,
                          Filtering filtering = Filtering::Smooth);

// Records a barrier that moves the image to a layout.
void transition(VkCommandBuffer commands, uint32_t id, VkImageLayout layout);

// The formats the engine's attachment formats map to. A three channel colour
// format is not an attachment format on every device, so it has an alpha
// channel. D24 is not on every device, so depth is 32 bit float.
VkFormat vkColorFormat(ColorFormat format);
VkFormat vkDepthFormat(DepthFormat format);

uint32_t createFramebuffer(const Framebuffer& framebuffer);
bool     findFramebuffer(uint32_t id, Framebuffer& out);
void     destroyFramebuffer(uint32_t id);

bool findImage(uint32_t id, Image& out);
void destroyImage(uint32_t id);

// Records commands into a command buffer of its own, submits them and waits.
// Any thread may call it.
void submitOnce(const std::function<void(VkCommandBuffer)>& record);

}  // namespace sponge::gpu::vulkan
