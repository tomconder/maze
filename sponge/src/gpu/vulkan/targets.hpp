#pragma once

// Rendering into the images of a render target. Only gpu/vulkan includes this
// header.

#include "gpu/vulkan/images.hpp"

#include <array>
#include <cstdint>

namespace sponge::gpu::vulkan {

// Opens a pass on a framebuffer id: 0 is the swapchain image. A colour clears
// attachment 0, a depth clears the depth image. Without a clear the pass keeps
// what the image holds. Returns false when there is nothing to draw to.
bool beginTargetRendering(uint32_t                    framebuffer,
                          const std::array<float, 4>* color,
                          const float*                depth);

// Moves the images of an offscreen pass back to the layout a shader samples.
// Call it after the rendering ended.
void finishOffscreen(uint32_t framebuffer);

// Ends the open rendering, if there is one, so a command that needs none can
// record, and starts it again after.
struct Suspended {
    bool     open        = false;
    uint32_t framebuffer = 0;
};

Suspended suspendRendering();
void      resumeRendering(const Suspended& suspended);

// Copies level 0 of every layer of an image. Both images have the same size,
// format and layers.
void copyImage(uint32_t source, uint32_t destination);

// Fills every level of an image from level 0. The image has a colour format
// that a blit filters.
void generateMipmaps(uint32_t id);

// Sets one colour attachment of a framebuffer to a value. In a pass on the
// framebuffer it clears inside the pass.
void clearColorAttachment(uint32_t framebuffer, uint32_t attachment,
                          const std::array<float, 4>& value);

// Points a framebuffer at other images. A pass that is open on it continues
// with the new images.
void retargetFramebuffer(uint32_t id, const Framebuffer& next);

}  // namespace sponge::gpu::vulkan
