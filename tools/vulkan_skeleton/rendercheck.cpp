#include "rendercheck.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>

namespace skeleton {

namespace {
constexpr size_t verticesPerTriangle = 3;
}  // namespace

namespace {

constexpr uint32_t cubeFaces        = 6;
constexpr uint32_t arrayLayers      = 2;
constexpr size_t   dummyBufferBytes = 256;

uint32_t layersFor(VkImageViewType type) {
    switch (type) {
        case VK_IMAGE_VIEW_TYPE_CUBE:
        case VK_IMAGE_VIEW_TYPE_CUBE_ARRAY:
            return cubeFaces;
        case VK_IMAGE_VIEW_TYPE_2D_ARRAY:
            return arrayLayers;
        default:
            return 1;
    }
}

uint32_t memoryRow(uint32_t row, RenderTarget target) {
    return target == RenderTarget::Offscreen ? row : targetSide - 1 - row;
}

bool matches(const std::vector<std::byte>& pixels, const Probe& probe,
             RenderTarget target) {
    const size_t at =
        (static_cast<size_t>(memoryRow(probe.row, target)) * targetSide +
         probe.x) *
        texelBytes;
    for (size_t channel = 0; channel < texelBytes; channel++) {
        const int actual = std::to_integer<int>(pixels[at + channel]);
        if (std::abs(actual - probe.expected[channel]) > probe.margin) {
            spdlog::warn("Probe ({}, {}): channel {} is {}, expected {}",
                         probe.x, probe.row, channel, actual,
                         probe.expected[channel]);
            return false;
        }
    }
    return true;
}

}  // namespace

// Draws into an offscreen image and reads it back. Row 0 of the result is the
// bottom of the picture for Offscreen and the top for Swapchain.
// The draws share one pass, in order. Depth is on when the first draw has it.
bool renderAndRead(VkDevice device, GpuMemory& memory,
                   std::span<const Draw> draws, RenderTarget target,
                   VkFormat format, size_t bytesPerTexel, VkPipelineCache cache,
                   std::vector<std::byte>& pixels) {
    std::vector<std::unique_ptr<DrawScene>> scenes;
    for (const Draw& draw : draws) {
        scenes.push_back(std::make_unique<DrawScene>(device, memory, draw,
                                                     format, target, cache));
        if (!scenes.back()->valid()) {
            return false;
        }
    }

    const bool       hasDepth = draws[0].state.depth == DepthMode::LessAndWrite;
    const VkExtent2D extent{ targetSide, targetSide };
    Image            image = memory.createImage(extent, format);
    Image            depth;
    if (hasDepth) {
        depth = memory.createDepthImage(extent, depthFormat);
    }
    memory.submitAndWait([&](VkCommandBuffer commandBuffer) {
        VkImageMemoryBarrier2 toAttachment{
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2
        };
        toAttachment.dstStageMask =
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        toAttachment.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        toAttachment.oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED;
        toAttachment.newLayout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        toAttachment.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toAttachment.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toAttachment.image               = image.image;
        toAttachment.subresourceRange    = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0,
                                             1 };
        VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers    = &toAttachment;
        vkCmdPipelineBarrier2(commandBuffer, &dependency);

        VkImageMemoryBarrier2 toDepth = toAttachment;
        if (hasDepth) {
            constexpr VkPipelineStageFlags2 depthStages =
                VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
            toDepth.dstStageMask = depthStages;
            toDepth.dstAccessMask =
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            toDepth.newLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            toDepth.image     = depth.image;
            toDepth.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            dependency.pImageMemoryBarriers     = &toDepth;
            vkCmdPipelineBarrier2(commandBuffer, &dependency);
            dependency.pImageMemoryBarriers = &toAttachment;
        }

        VkRenderingAttachmentInfo color{
            VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
        };
        color.imageView   = image.view;
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo rendering{ VK_STRUCTURE_TYPE_RENDERING_INFO };
        rendering.renderArea           = { { 0, 0 }, extent };
        rendering.layerCount           = 1;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments    = &color;
        VkRenderingAttachmentInfo depthAttachment{
            VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
        };
        depthAttachment.imageView   = depth.view;
        depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        depthAttachment.loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depthAttachment.storeOp     = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depthAttachment.clearValue.depthStencil = { 1.F, 0 };
        if (hasDepth) {
            rendering.pDepthAttachment = &depthAttachment;
        }
        vkCmdBeginRendering(commandBuffer, &rendering);
        for (const auto& scene : scenes) {
            scene->record(commandBuffer, extent);
        }
        vkCmdEndRendering(commandBuffer);

        VkImageMemoryBarrier2 toRead = toAttachment;
        toRead.srcStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        toRead.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        toRead.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        toRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        toRead.oldLayout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        toRead.newLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        dependency.pImageMemoryBarriers = &toRead;
        vkCmdPipelineBarrier2(commandBuffer, &dependency);
    });

    pixels.resize(static_cast<size_t>(targetSide) * targetSide * bytesPerTexel);
    memory.download(image, pixels);
    memory.destroy(image);
    memory.destroy(depth);
    return true;
}

bool checkDraw(VkDevice device, GpuMemory& memory, std::span<const Draw> draws,
               std::string_view label, std::span<const Probe> probes,
               VkPipelineCache cache) {
    bool ok = true;
    for (const RenderTarget target :
         { RenderTarget::Offscreen, RenderTarget::Swapchain }) {
        std::vector<std::byte> pixels;
        bool passed = renderAndRead(device, memory, draws, target, targetFormat,
                                    texelBytes, cache, pixels);
        for (const Probe& probe : probes) {
            passed = passed && matches(pixels, probe, target);
        }
        spdlog::info("Pipeline check: {} {} {}", label,
                     target == RenderTarget::Offscreen ? "offscreen" :
                                                         "swapchain",
                     passed ? "ok" : "FAILED");
        ok = ok && passed;
    }
    return ok;
}

DummyResources makeDummies(GpuMemory& memory, const ShaderModule& fragment,
                           VkSampler sampler) {
    DummyResources result;
    for (const ReflectedBinding& binding : fragment.bindings) {
        if (binding.type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {
            const uint32_t layers = layersFor(binding.imageViewType);
            Image image = memory.createImage({ 1, 1 }, VK_FORMAT_R8G8B8A8_UNORM,
                                             layers, binding.imageViewType);
            const std::vector<std::byte> texels(layers * texelBytes,
                                                std::byte{ 255 });
            memory.upload(image, texels);
            auto& stored =
                result.images.emplace(binding.name, image).first->second;
            result.textures[binding.name] = { &stored, sampler };
        } else if (binding.type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) {
            Buffer buffer =
                memory.createBuffer(dummyBufferBytes,
                                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                        VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                    MemoryKind::DeviceLocal);
            const std::vector<std::byte> zeros(dummyBufferBytes);
            memory.upload(buffer, zeros);
            auto& stored =
                result.buffers.emplace(binding.name, buffer).first->second;
            result.bufferPointers[binding.name] = &stored;
        }
    }
    return result;
}

void destroyDummies(GpuMemory& memory, DummyResources& dummies) {
    for (auto& [name, image] : dummies.images) {
        memory.destroy(image);
    }
    for (auto& [name, buffer] : dummies.buffers) {
        memory.destroy(buffer);
    }
    dummies = {};
}

float halfToFloat(uint16_t bits) {
    const uint32_t sign     = (bits >> 15) & 1U;
    const uint32_t exponent = (bits >> 10) & 0x1FU;
    const uint32_t mantissa = bits & 0x3FFU;
    float          value    = 0.F;
    if (exponent == 0) {
        value = std::ldexp(static_cast<float>(mantissa), -24);
    } else if (exponent == 31) {
        value = mantissa == 0 ? INFINITY : NAN;
    } else {
        value = std::ldexp(static_cast<float>(mantissa | 0x400U),
                           static_cast<int>(exponent) - 25);
    }
    return sign != 0 ? -value : value;
}

void reverseWinding(Draw& draw, size_t floatsPerVertex) {
    const size_t floatsPerTriangle = floatsPerVertex * verticesPerTriangle;
    for (size_t triangle = 0; triangle < draw.vertices.size();
         triangle += floatsPerTriangle) {
        std::swap_ranges(
            draw.vertices.begin() +
                static_cast<ptrdiff_t>(triangle + floatsPerVertex),
            draw.vertices.begin() +
                static_cast<ptrdiff_t>(triangle + 2 * floatsPerVertex),
            draw.vertices.begin() +
                static_cast<ptrdiff_t>(triangle + 2 * floatsPerVertex));
    }
}

VkImageMemoryBarrier2
    layoutBarrier(VkImage image, VkImageAspectFlags aspect, uint32_t layers,
                  VkImageLayout from, VkImageLayout to,
                  VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                  VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    VkImageMemoryBarrier2 result{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
    result.srcStageMask        = srcStage;
    result.srcAccessMask       = srcAccess;
    result.dstStageMask        = dstStage;
    result.dstAccessMask       = dstAccess;
    result.oldLayout           = from;
    result.newLayout           = to;
    result.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    result.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    result.image               = image;
    result.subresourceRange    = { aspect, 0, 1, 0, layers };
    return result;
}

uint16_t floatToHalf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const uint32_t sign     = (bits >> 16) & 0x8000U;
    const int      exponent = static_cast<int>((bits >> 23) & 0xFFU) - 127 + 15;
    const uint32_t mantissa = bits & 0x7FFFFFU;
    if (exponent <= 0) {
        return static_cast<uint16_t>(sign);
    }
    if (exponent >= 31) {
        return static_cast<uint16_t>(sign | 0x7C00U);
    }
    uint32_t half = (static_cast<uint32_t>(exponent) << 10) | (mantissa >> 13);
    if ((mantissa & 0x1000U) != 0) {
        half++;
    }
    return static_cast<uint16_t>(sign | half);
}

}  // namespace skeleton
