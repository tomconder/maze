#include "gpu/vulkan/targets.hpp"
#include "gpu/vulkan/dynamicstate.hpp"

#include "logging/log.hpp"

#include <algorithm>
#include <vector>

namespace sponge::gpu::vulkan {

bool beginTargetRendering(const uint32_t              framebuffer,
                          const std::array<float, 4>* color,
                          const float*                depth) {
    if (framebuffer == 0) {
        return beginBackbufferRendering(color);
    }

    Framebuffer target;
    if (!findFramebuffer(framebuffer, target) || target.colors.empty()) {
        SPONGE_GPU_ERROR("Unknown framebuffer {}", framebuffer);
        return false;
    }

    VkCommandBuffer commands = frameCommands();
    State&          s        = state();

    std::vector<VkRenderingAttachmentInfo> colors;
    Image                                  first;
    for (const uint32_t id : target.colors) {
        Image image;
        if (!findImage(id, image)) {
            return false;
        }
        transition(commands, id, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

        VkRenderingAttachmentInfo attachment{
            VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
        };
        attachment.imageView   = image.view;
        attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachment.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
        // Only the first colour attachment clears.
        const bool clears = color != nullptr && colors.empty();
        attachment.loadOp =
            clears ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        if (clears) {
            attachment.clearValue.color = { { (*color)[0], (*color)[1],
                                              (*color)[2], (*color)[3] } };
        }
        if (colors.empty()) {
            first = image;
        }
        colors.push_back(attachment);
    }

    VkRenderingAttachmentInfo depthAttachment{
        VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
    };
    if (target.depth != 0) {
        Image image;
        if (!findImage(target.depth, image)) {
            return false;
        }
        transition(commands, target.depth,
                   VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
        depthAttachment.imageView   = image.view;
        depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        depthAttachment.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
        depthAttachment.loadOp      = depth != nullptr ?
                                          VK_ATTACHMENT_LOAD_OP_CLEAR :
                                          VK_ATTACHMENT_LOAD_OP_LOAD;
        depthAttachment.clearValue.depthStencil = { depth != nullptr ? *depth :
                                                                       1.F,
                                                    0 };
    }

    const VkExtent2D extent{ first.width, first.height };
    VkRenderingInfo  rendering{ VK_STRUCTURE_TYPE_RENDERING_INFO };
    rendering.renderArea           = { { 0, 0 }, extent };
    rendering.layerCount           = 1;
    rendering.colorAttachmentCount = static_cast<uint32_t>(colors.size());
    rendering.pColorAttachments    = colors.data();
    rendering.pDepthAttachment = target.depth != 0 ? &depthAttachment : nullptr;
    state().dispatch.cmdBeginRenderingKHR(commands, &rendering);

    s.pass = { commands, PassFlip::None, extent, framebuffer };
    for (const uint32_t id : target.colors) {
        Image image;
        findImage(id, image);
        s.pass.colors[s.pass.colorCount++] = image.format;
    }
    if (target.depth != 0) {
        Image image;
        findImage(target.depth, image);
        s.pass.depth = image.format;
    }
    return true;
}

void finishOffscreen(const uint32_t framebuffer) {
    Framebuffer target;
    if (framebuffer == 0 || !findFramebuffer(framebuffer, target)) {
        return;
    }
    VkCommandBuffer commands = frameCommands();
    for (const uint32_t id : target.colors) {
        transition(commands, id, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    if (target.depth != 0) {
        transition(commands, target.depth,
                   VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    }
}

Suspended suspendRendering() {
    Suspended    suspended;
    const State& s = state();
    if (s.pass.commands == VK_NULL_HANDLE) {
        return suspended;
    }
    suspended = { true, s.pass.framebuffer };
    endRendering();
    return suspended;
}

void resumeRendering(const Suspended& suspended) {
    if (suspended.open) {
        beginTargetRendering(suspended.framebuffer, nullptr, nullptr);
    }
}

namespace {

VkImageLayout restLayout(const Image& image) {
    return image.aspect == VK_IMAGE_ASPECT_DEPTH_BIT ?
               VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL :
               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

}  // namespace

void copyImage(const uint32_t source, const uint32_t destination) {
    Image from;
    Image to;
    if (!findImage(source, from) || !findImage(destination, to)) {
        return;
    }
    const Suspended suspended = suspendRendering();
    VkCommandBuffer commands  = frameCommands();

    transition(commands, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    transition(commands, destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageCopy region{};
    region.srcSubresource = { from.aspect, 0, 0, from.layers };
    region.dstSubresource = region.srcSubresource;
    region.extent         = { from.width, from.height, 1 };
    vkCmdCopyImage(commands, from.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   to.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    transition(commands, source, restLayout(from));
    transition(commands, destination, restLayout(to));

    resumeRendering(suspended);
}

void generateMipmaps(const uint32_t id) {
    Image image;
    if (!findImage(id, image) || image.levels < 2) {
        return;
    }
    const Suspended suspended = suspendRendering();
    VkCommandBuffer commands  = frameCommands();

    // Every level is a blit destination, then the source of the next level.
    transition(commands, id, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    VkImageMemoryBarrier2 barrier{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
    barrier.srcStageMask        = VK_PIPELINE_STAGE_2_BLIT_BIT;
    barrier.srcAccessMask       = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.dstStageMask        = VK_PIPELINE_STAGE_2_BLIT_BIT;
    barrier.dstAccessMask       = VK_ACCESS_2_TRANSFER_READ_BIT;
    barrier.oldLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image               = image.handle;
    VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers    = &barrier;

    for (uint32_t level = 1; level <= image.levels; level++) {
        barrier.subresourceRange = { image.aspect, level - 1, 1, 0,
                                     image.layers };
        state().dispatch.cmdPipelineBarrier2KHR(commands, &dependency);
        if (level == image.levels) {
            break;
        }

        const auto size = [&](const uint32_t base, const uint32_t at) {
            return static_cast<int32_t>(std::max(1U, base >> at));
        };
        VkImageBlit blit{};
        blit.srcSubresource = { image.aspect, level - 1, 0, image.layers };
        blit.srcOffsets[1]  = { size(image.width, level - 1),
                                size(image.height, level - 1), 1 };
        blit.dstSubresource = { image.aspect, level, 0, image.layers };
        blit.dstOffsets[1]  = { size(image.width, level),
                                size(image.height, level), 1 };
        vkCmdBlitImage(commands, image.handle,
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.handle,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                       VK_FILTER_LINEAR);
    }
    markLayout(id, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    transition(commands, id, restLayout(image));

    resumeRendering(suspended);
}

void clearColorAttachment(const uint32_t framebuffer, const uint32_t attachment,
                          const std::array<float, 4>& value) {
    VkClearColorValue clear{};
    for (size_t i = 0; i < value.size(); i++) {
        clear.float32[i] = value[i];
    }

    const State& s = state();
    // The swapchain image has no framebuffer entry, so an open pass is cleared
    // before the lookup.
    if (s.pass.commands != VK_NULL_HANDLE &&
        s.pass.framebuffer == framebuffer && attachment < s.pass.colorCount) {
        VkClearAttachment inPass{};
        inPass.aspectMask       = VK_IMAGE_ASPECT_COLOR_BIT;
        inPass.colorAttachment  = attachment;
        inPass.clearValue.color = clear;
        const VkClearRect rect{ { { 0, 0 }, s.pass.extent }, 0, 1 };
        vkCmdClearAttachments(s.pass.commands, 1, &inPass, 1, &rect);
        return;
    }

    Framebuffer target;
    if (!findFramebuffer(framebuffer, target) ||
        attachment >= target.colors.size()) {
        return;
    }
    Image image;
    if (!findImage(target.colors[attachment], image)) {
        return;
    }
    const Suspended suspended = suspendRendering();
    VkCommandBuffer commands  = frameCommands();
    transition(commands, target.colors[attachment],
               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    const VkImageSubresourceRange range{ image.aspect, 0, image.levels, 0,
                                         image.layers };
    vkCmdClearColorImage(commands, image.handle,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1,
                         &range);
    transition(commands, target.colors[attachment], restLayout(image));
    resumeRendering(suspended);
}

void retargetFramebuffer(const uint32_t id, const Framebuffer& next) {
    Framebuffer current;
    if (findFramebuffer(id, current) && current.colors == next.colors &&
        current.depth == next.depth) {
        return;
    }
    updateFramebuffer(id, next);

    const State& s = state();
    if (s.pass.commands != VK_NULL_HANDLE && s.pass.framebuffer == id) {
        const Suspended suspended = suspendRendering();
        // Only the last attachment goes back to the read layout when the pass
        // ends. The ones that this swap drops must go back now.
        for (const uint32_t old : current.colors) {
            transition(frameCommands(), old,
                       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
        resumeRendering(suspended);
        // The images may have another size than the ones before.
        recordDynamicState();
    }
}

}  // namespace sponge::gpu::vulkan
