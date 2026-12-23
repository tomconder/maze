#include "prepasscheck.hpp"

#include "drawscene.hpp"
#include "rendercheck.hpp"
#include "samples.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <string_view>

namespace skeleton {

namespace {

constexpr size_t   halfBytes        = 2;
constexpr size_t   velocityBytes    = 2 * halfBytes;
constexpr size_t   normalBytes      = 4 * halfBytes;
constexpr size_t   depthBytes       = 4;
constexpr float    halfTolerance    = 1e-3F;
constexpr float    depthTolerance   = 1e-5F;
constexpr float    clearDepth       = 1.F;
constexpr float    drawnDepth       = middleDepth;
constexpr uint32_t maskedLeftTexel  = 0xFFFFFFFFU;  // alpha 255
constexpr uint32_t maskedRightTexel = 0x00FFFFFFU;  // alpha 0

struct Targets {
    std::vector<std::byte> velocity;
    std::vector<std::byte> normal;
    std::vector<std::byte> depth;
};

// What a pixel must hold. The velocity and the normal are four floats each.
struct Expected {
    uint32_t             x;
    uint32_t             row;  // from the bottom of the picture
    std::array<float, 2> velocity;
    std::array<float, 4> normal;
    float                depth;
};

constexpr Expected untouched(uint32_t x) {
    return { x, 25, { 0.F, 0.F }, { 0.F, 0.F, 0.F, 0.F }, clearDepth };
}

float halfAt(const std::vector<std::byte>& bytes, size_t texel,
             size_t bytesPerTexel, size_t channel) {
    uint16_t bits = 0;
    std::memcpy(&bits, &bytes[texel * bytesPerTexel + channel * halfBytes],
                sizeof(bits));
    return halfToFloat(bits);
}

bool matches(const Targets& targets, const Expected& expected,
             std::string_view label) {
    const size_t texel =
        static_cast<size_t>(expected.row) * targetSide + expected.x;
    bool ok = true;
    for (size_t channel = 0; channel < expected.velocity.size(); channel++) {
        const float actual =
            halfAt(targets.velocity, texel, velocityBytes, channel);
        if (std::abs(actual - expected.velocity[channel]) > halfTolerance) {
            spdlog::warn("{} ({}, {}): velocity {} is {}, expected {}", label,
                         expected.x, expected.row, channel, actual,
                         expected.velocity[channel]);
            ok = false;
        }
    }
    for (size_t channel = 0; channel < expected.normal.size(); channel++) {
        const float actual =
            halfAt(targets.normal, texel, normalBytes, channel);
        if (std::abs(actual - expected.normal[channel]) > halfTolerance) {
            spdlog::warn("{} ({}, {}): normal {} is {}, expected {}", label,
                         expected.x, expected.row, channel, actual,
                         expected.normal[channel]);
            ok = false;
        }
    }
    float depth = 0.F;
    std::memcpy(&depth, &targets.depth[texel * depthBytes], sizeof(depth));
    if (std::abs(depth - expected.depth) > depthTolerance) {
        spdlog::warn("{} ({}, {}): depth is {}, expected {}", label, expected.x,
                     expected.row, depth, expected.depth);
        ok = false;
    }
    return ok;
}

// Copies one attachment into a device buffer inside the recording.
void copyOut(VkCommandBuffer commandBuffer, VkImage image,
             VkImageAspectFlags aspect, const Buffer& buffer) {
    VkBufferImageCopy region{};
    region.imageSubresource = { aspect, 0, 0, 1 };
    region.imageExtent      = { targetSide, targetSide, 1 };
    vkCmdCopyImageToBuffer(commandBuffer, image,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer.buffer,
                           1, &region);
}

// Draws `frame` of a scene that has `frames` frames in flight.
bool render(VkDevice device, GpuMemory& memory, const Draw& draw,
            VkPipelineCache cache, Targets& out, uint32_t frames = 1,
            uint32_t frame = 0) {
    DrawScene scene(device, memory, draw, velocityFormat,
                    RenderTarget::Offscreen, cache, frames);
    if (!scene.valid()) {
        return false;
    }

    const VkExtent2D extent{ targetSide, targetSide };
    Image            velocity = memory.createImage(extent, velocityFormat);
    Image            normal   = memory.createImage(extent, normalFormat);
    Image            depth    = memory.createDepthImage(extent, depthFormat);

    const auto makeCopy = [&](size_t bytes) {
        return memory.createBuffer(targetSide * targetSide * bytes,
                                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                       VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                   MemoryKind::DeviceLocal);
    };
    Buffer velocityCopy = makeCopy(velocityBytes);
    Buffer normalCopy   = makeCopy(normalBytes);
    Buffer depthCopy    = makeCopy(depthBytes);

    memory.submitAndWait([&](VkCommandBuffer commandBuffer) {
        constexpr VkPipelineStageFlags2 colorStage =
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        constexpr VkPipelineStageFlags2 depthStages =
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        constexpr VkAccessFlags2 depthAccess =
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        const std::array<VkImageMemoryBarrier2, 3> toWrite{
            layoutBarrier(velocity.image, VK_IMAGE_ASPECT_COLOR_BIT, 1,
                          VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_PIPELINE_STAGE_2_NONE, 0, colorStage,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
            layoutBarrier(normal.image, VK_IMAGE_ASPECT_COLOR_BIT, 1,
                          VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_PIPELINE_STAGE_2_NONE, 0, colorStage,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
            layoutBarrier(depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, 1,
                          VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                          VK_PIPELINE_STAGE_2_NONE, 0, depthStages,
                          depthAccess),
        };
        VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        dependency.imageMemoryBarrierCount =
            static_cast<uint32_t>(toWrite.size());
        dependency.pImageMemoryBarriers = toWrite.data();
        vkCmdPipelineBarrier2(commandBuffer, &dependency);

        std::array<VkRenderingAttachmentInfo, 2> colors{};
        const std::array<VkImageView, 2> views{ velocity.view, normal.view };
        for (size_t i = 0; i < colors.size(); i++) {
            colors[i].sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            colors[i].imageView   = views[i];
            colors[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            colors[i].loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
            colors[i].storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
        }
        VkRenderingAttachmentInfo depthAttachment{
            VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
        };
        depthAttachment.imageView   = depth.view;
        depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        depthAttachment.loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depthAttachment.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
        depthAttachment.clearValue.depthStencil = { clearDepth, 0 };
        VkRenderingInfo rendering{ VK_STRUCTURE_TYPE_RENDERING_INFO };
        rendering.renderArea           = { { 0, 0 }, extent };
        rendering.layerCount           = 1;
        rendering.colorAttachmentCount = static_cast<uint32_t>(colors.size());
        rendering.pColorAttachments    = colors.data();
        rendering.pDepthAttachment     = &depthAttachment;
        vkCmdBeginRendering(commandBuffer, &rendering);
        scene.record(commandBuffer, extent, frame);
        vkCmdEndRendering(commandBuffer);

        const std::array<VkImageMemoryBarrier2, 3> toCopy{
            layoutBarrier(velocity.image, VK_IMAGE_ASPECT_COLOR_BIT, 1,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, colorStage,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_COPY_BIT,
                          VK_ACCESS_2_TRANSFER_READ_BIT),
            layoutBarrier(normal.image, VK_IMAGE_ASPECT_COLOR_BIT, 1,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, colorStage,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_COPY_BIT,
                          VK_ACCESS_2_TRANSFER_READ_BIT),
            layoutBarrier(depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, 1,
                          VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, depthStages,
                          VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_COPY_BIT,
                          VK_ACCESS_2_TRANSFER_READ_BIT),
        };
        dependency.pImageMemoryBarriers = toCopy.data();
        vkCmdPipelineBarrier2(commandBuffer, &dependency);
        copyOut(commandBuffer, velocity.image, VK_IMAGE_ASPECT_COLOR_BIT,
                velocityCopy);
        copyOut(commandBuffer, normal.image, VK_IMAGE_ASPECT_COLOR_BIT,
                normalCopy);
        copyOut(commandBuffer, depth.image, VK_IMAGE_ASPECT_DEPTH_BIT,
                depthCopy);
    });

    out.velocity.resize(targetSide * targetSide * velocityBytes);
    out.normal.resize(targetSide * targetSide * normalBytes);
    out.depth.resize(targetSide * targetSide * depthBytes);
    memory.download(velocityCopy, out.velocity);
    memory.download(normalCopy, out.normal);
    memory.download(depthCopy, out.depth);

    memory.destroy(velocityCopy);
    memory.destroy(normalCopy);
    memory.destroy(depthCopy);
    memory.destroy(velocity);
    memory.destroy(normal);
    memory.destroy(depth);
    return true;
}

bool run(VkDevice device, GpuMemory& memory, const Draw& draw,
         std::string_view label, std::span<const Expected> expectations,
         VkPipelineCache cache, uint32_t frames = 1, uint32_t frame = 0) {
    Targets targets;
    bool    ok = render(device, memory, draw, cache, targets, frames, frame);
    for (const Expected& expected : expectations) {
        ok = ok && matches(targets, expected, label);
    }
    spdlog::info("Prepass check: {} {}", label, ok ? "ok" : "FAILED");
    return ok;
}

}  // namespace

bool checkPrepass(VkDevice device, GpuMemory& memory,
                  const std::vector<ShaderModule>& shaders,
                  VkPipelineCache                  cache) {
    const VkExtent2D   extent{ targetSide, targetSide };
    constexpr float    moved  = -prepassShift / static_cast<float>(targetSide);
    constexpr uint32_t centre = 64;
    constexpr uint32_t row    = 25;

    const Expected front{ centre,
                          row,
                          { moved, 0.F },
                          { 0.F, 0.F, 1.F, prepassReflectivity },
                          drawnDepth };
    const Expected back{ centre,
                         row,
                         { moved, 0.F },
                         { 0.F, 0.F, -1.F, prepassReflectivity },
                         drawnDepth };

    bool ok = true;

    const auto opaque =
        prepassDraw(shaders, extent, PrepassVariant::Opaque, {}, {});
    if (!opaque) {
        return false;
    }
    const std::array<Expected, 2> opaqueExpected{ front, untouched(5) };
    ok = run(device, memory, *opaque, "opaque", opaqueExpected, cache) && ok;

    // A back face of a double sided mesh gets the normal flipped.
    Draw backFace = *opaque;
    reverseWinding(backFace, pbrFloatsPerVertex);
    const std::array<Expected, 1> backExpected{ back };
    ok = run(device, memory, backFace, "back face", backExpected, cache) && ok;

    // The masked variant: the left texel of the albedo is opaque and the right
    // one is transparent, so the right half of the rectangle must stay clear.
    VkSamplerCreateInfo samplerInfo{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    samplerInfo.magFilter    = VK_FILTER_NEAREST;
    samplerInfo.minFilter    = VK_FILTER_NEAREST;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler        = VK_NULL_HANDLE;
    vkCreateSampler(device, &samplerInfo, nullptr, &sampler);

    Image albedo = memory.createImage({ 2, 1 }, VK_FORMAT_R8G8B8A8_UNORM);
    const std::array<uint32_t, 2> texels{ maskedLeftTexel, maskedRightTexel };
    memory.upload(albedo, std::as_bytes(std::span(texels)));
    const auto masked =
        prepassDraw(shaders, extent, PrepassVariant::Masked,
                    { { "albedoMap", { &albedo, sampler } } }, {});
    if (masked) {
        constexpr uint32_t keptX      = 30;
        constexpr uint32_t discardedX = 100;
        Expected           kept       = front;
        kept.x                        = keptX;
        const std::array<Expected, 2> maskedExpected{ kept,
                                                      untouched(discardedX) };
        ok =
            run(device, memory, *masked, "masked", maskedExpected, cache) && ok;
    } else {
        ok = false;
    }
    memory.destroy(albedo);
    vkDestroySampler(device, sampler, nullptr);

    // Two instanced cubes: each must read its own position and previous
    // position. A cube has no normal, so its normal target stays zero.
    const auto instances      = cubeInstanceData();
    Buffer     instanceBuffer = memory.createBuffer(
        sizeof(instances),
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        MemoryKind::DeviceLocal);
    memory.upload(instanceBuffer, std::as_bytes(std::span(instances)));
    const auto cubes = prepassDraw(shaders, extent, PrepassVariant::Cube, {},
                                   { { "cubeInstances", &instanceBuffer } });
    if (cubes) {
        constexpr uint32_t            firstX  = 32;
        constexpr uint32_t            secondX = 96;
        const std::array<Expected, 3> cubeExpected{
            Expected{
                firstX, row, { 0.F, 0.F }, { 0.F, 0.F, 0.F, 0.F }, drawnDepth },
            Expected{ secondX,
                      row,
                      { moved, 0.F },
                      { 0.F, 0.F, 0.F, 0.F },
                      drawnDepth },
            untouched(centre),
        };
        ok = run(device, memory, *cubes, "instanced cubes", cubeExpected,
                 cache) &&
             ok;
    } else {
        ok = false;
    }
    memory.destroy(instanceBuffer);

    // One instance buffer per frame in flight: frame 1 has the first cube in
    // the middle and frame 0 keeps its own data.
    constexpr uint32_t secondFrame = 1;
    constexpr uint32_t frameCount  = 2;
    constexpr size_t   currentX    = 0;  // centre x of instance 0
    constexpr size_t   previousX   = 4;  // previous centre x of instance 0
    auto               moved1      = cubeInstanceData();
    moved1[currentX]               = static_cast<float>(centre);
    moved1[previousX]              = static_cast<float>(centre);
    std::array<Buffer, frameCount>                      perFrame;
    const std::array<std::array<float, 24>, frameCount> data{ instances,
                                                              moved1 };
    for (uint32_t i = 0; i < frameCount; i++) {
        perFrame[i] = memory.createBuffer(sizeof(instances),
                                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                              VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                          MemoryKind::DeviceLocal);
        memory.upload(perFrame[i], std::as_bytes(std::span(data[i])));
    }
    auto framed = prepassDraw(shaders, extent, PrepassVariant::Cube, {},
                              { { "cubeInstances", &perFrame[0] } });
    if (framed) {
        framed->frameBuffers["cubeInstances"] = { &perFrame[0], &perFrame[1] };
        framed->buffers.clear();
        constexpr uint32_t            firstX = 32;
        const std::array<Expected, 2> firstFrame{
            Expected{
                firstX, row, { 0.F, 0.F }, { 0.F, 0.F, 0.F, 0.F }, drawnDepth },
            untouched(centre),
        };
        const std::array<Expected, 2> secondFrameExpected{
            Expected{
                centre, row, { 0.F, 0.F }, { 0.F, 0.F, 0.F, 0.F }, drawnDepth },
            untouched(firstX),
        };
        ok = run(device, memory, *framed, "storage of frame 0", firstFrame,
                 cache, frameCount, 0) &&
             ok;
        ok = run(device, memory, *framed, "storage of frame 1",
                 secondFrameExpected, cache, frameCount, secondFrame) &&
             ok;
    } else {
        ok = false;
    }
    for (Buffer& buffer : perFrame) {
        memory.destroy(buffer);
    }
    return ok;
}

}  // namespace skeleton
