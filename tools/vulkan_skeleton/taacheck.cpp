#include "taacheck.hpp"

#include "drawscene.hpp"
#include "rendercheck.hpp"
#include "samples.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace skeleton {

namespace {

constexpr VkFormat historyFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr size_t   historyBytes  = 8;
constexpr float    rampDivisor   = 127.F;  // history at column i is i / 127
constexpr float    halfTolerance = 2e-3F;
constexpr uint32_t rowUnderTest  = 25;
constexpr uint32_t presentSlope  = 2;  // present input value = row * 2

// The history: a ramp along x. The new frame: a one pixel checker, so every 3x3
// box spans 0 to 1 and the clamp never changes the history.
float rampAt(uint32_t column) {
    return static_cast<float>(column) / rampDivisor;
}

float checkerAt(uint32_t column, uint32_t row) {
    return ((column + row) & 1U) != 0 ? 1.F : 0.F;
}

struct Probe1 {
    uint32_t    column;
    uint32_t    row;
    float       expected;
    const char* what;
};

template <typename Value>
std::vector<std::byte> texels(Value value) {
    std::vector<std::byte> bytes(targetSide * targetSide * historyBytes);
    for (uint32_t row = 0; row < targetSide; row++) {
        for (uint32_t column = 0; column < targetSide; column++) {
            const uint16_t level = floatToHalf(value(column, row));
            const std::array<uint16_t, 4> pixel = { level, level, level,
                                                    floatToHalf(1.F) };
            std::memcpy(&bytes[(row * targetSide + column) * historyBytes],
                        pixel.data(), sizeof(pixel));
        }
    }
    return bytes;
}

VkSampler makeSampler(VkDevice device, VkFilter filter) {
    VkSamplerCreateInfo info{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    info.magFilter    = filter;
    info.minFilter    = filter;
    info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler = VK_NULL_HANDLE;
    vkCreateSampler(device, &info, nullptr, &sampler);
    return sampler;
}

float resultAt(const std::vector<std::byte>& bytes, uint32_t column,
               uint32_t row) {
    uint16_t bits = 0;
    std::memcpy(&bits, &bytes[(row * targetSide + column) * historyBytes],
                sizeof(bits));
    return halfToFloat(bits);
}

// Draws the prepass, then the resolve, and returns the resolved image.
bool resolve(VkDevice device, GpuMemory& memory,
             const std::vector<ShaderModule>& shaders, VkPipelineCache cache,
             std::vector<std::byte>& result) {
    const VkExtent2D extent{ targetSide, targetSide };
    Image            velocity = memory.createImage(extent, velocityFormat);
    Image            normal   = memory.createImage(extent, normalFormat);
    Image            depth    = memory.createDepthImage(extent, depthFormat);
    Image            current  = memory.createImage(extent, historyFormat);
    Image            history  = memory.createImage(extent, historyFormat);
    Image            output   = memory.createImage(extent, historyFormat);
    memory.upload(current, texels(checkerAt));
    memory.upload(history, texels([](uint32_t column, uint32_t) {
                      return rampAt(column);
                  }));
    VkSampler nearest = makeSampler(device, VK_FILTER_NEAREST);
    VkSampler linear  = makeSampler(device, VK_FILTER_LINEAR);

    bool       ok = false;
    const auto prepassDescription =
        prepassDraw(shaders, extent, PrepassVariant::Opaque, {}, {});
    const auto resolveDescription = taaResolveDraw(
        shaders, extent,
        { { "currentTex", { &current, nearest } },
          { "historyTex", { &history, linear } },
          { "depthTex",
            { &depth, nearest,
              VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL } },
          { "velocityTex", { &velocity, nearest } } });
    if (prepassDescription && resolveDescription) {
        DrawScene prepass(device, memory, *prepassDescription, velocityFormat,
                          RenderTarget::Offscreen, cache);
        DrawScene resolveScene(device, memory, *resolveDescription,
                               historyFormat, RenderTarget::Offscreen, cache);
        ok = prepass.valid() && resolveScene.valid();
        if (ok) {
            memory.submitAndWait([&](VkCommandBuffer commandBuffer) {
                constexpr VkPipelineStageFlags2 colorStage =
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                constexpr VkPipelineStageFlags2 depthStages =
                    VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                    VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
                constexpr VkAccessFlags2 colorWrite =
                    VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                const auto toColor = [&](const Image& image) {
                    return layoutBarrier(
                        image.image, VK_IMAGE_ASPECT_COLOR_BIT, 1,
                        VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_NONE, 0, colorStage, colorWrite);
                };
                const std::array<VkImageMemoryBarrier2, 4> toWrite{
                    toColor(velocity),
                    toColor(normal),
                    toColor(output),
                    layoutBarrier(
                        depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, 1,
                        VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_NONE, 0, depthStages,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT),
                };
                VkDependencyInfo dependency{
                    VK_STRUCTURE_TYPE_DEPENDENCY_INFO
                };
                dependency.imageMemoryBarrierCount =
                    static_cast<uint32_t>(toWrite.size());
                dependency.pImageMemoryBarriers = toWrite.data();
                vkCmdPipelineBarrier2(commandBuffer, &dependency);

                // Pass 1: the prepass.
                std::array<VkRenderingAttachmentInfo, 2> colors{};
                const std::array<VkImageView, 2>         views{ velocity.view,
                                                                normal.view };
                for (size_t i = 0; i < colors.size(); i++) {
                    colors[i].sType =
                        VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                    colors[i].imageView = views[i];
                    colors[i].imageLayout =
                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    colors[i].loadOp  = VK_ATTACHMENT_LOAD_OP_CLEAR;
                    colors[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                }
                VkRenderingAttachmentInfo depthAttachment{
                    VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
                };
                depthAttachment.imageView = depth.view;
                depthAttachment.imageLayout =
                    VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
                depthAttachment.loadOp  = VK_ATTACHMENT_LOAD_OP_CLEAR;
                depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                depthAttachment.clearValue.depthStencil = { 1.F, 0 };
                VkRenderingInfo rendering{ VK_STRUCTURE_TYPE_RENDERING_INFO };
                rendering.renderArea = { { 0, 0 }, extent };
                rendering.layerCount = 1;
                rendering.colorAttachmentCount =
                    static_cast<uint32_t>(colors.size());
                rendering.pColorAttachments = colors.data();
                rendering.pDepthAttachment  = &depthAttachment;
                vkCmdBeginRendering(commandBuffer, &rendering);
                prepass.record(commandBuffer, extent);
                vkCmdEndRendering(commandBuffer);

                // Velocity and depth become inputs of the resolve.
                const std::array<VkImageMemoryBarrier2, 2> toRead{
                    layoutBarrier(velocity.image, VK_IMAGE_ASPECT_COLOR_BIT, 1,
                                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  colorStage, colorWrite,
                                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
                    layoutBarrier(
                        depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, 1,
                        VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                        depthStages,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
                };
                dependency.imageMemoryBarrierCount =
                    static_cast<uint32_t>(toRead.size());
                dependency.pImageMemoryBarriers = toRead.data();
                vkCmdPipelineBarrier2(commandBuffer, &dependency);

                // Pass 2: the resolve.
                VkRenderingAttachmentInfo target = colors[0];
                target.imageView                 = output.view;
                rendering.colorAttachmentCount   = 1;
                rendering.pColorAttachments      = &target;
                rendering.pDepthAttachment       = nullptr;
                vkCmdBeginRendering(commandBuffer, &rendering);
                resolveScene.record(commandBuffer, extent);
                vkCmdEndRendering(commandBuffer);

                const VkImageMemoryBarrier2 toSample = layoutBarrier(
                    output.image, VK_IMAGE_ASPECT_COLOR_BIT, 1,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, colorStage,
                    colorWrite, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
                dependency.imageMemoryBarrierCount = 1;
                dependency.pImageMemoryBarriers    = &toSample;
                vkCmdPipelineBarrier2(commandBuffer, &dependency);
            });
            result.resize(targetSide * targetSide * historyBytes);
            memory.download(output, result);
        }
    }

    vkDestroySampler(device, nearest, nullptr);
    vkDestroySampler(device, linear, nullptr);
    for (Image* image :
         { &velocity, &normal, &depth, &current, &history, &output }) {
        memory.destroy(*image);
    }
    return ok;
}

bool checkResolve(VkDevice device, GpuMemory& memory,
                  const std::vector<ShaderModule>& shaders,
                  VkPipelineCache                  cache) {
    std::vector<std::byte> result;
    bool                   ok = resolve(device, memory, shaders, cache, result);

    // Inside the rectangle the prepass drew, so the velocity moves the lookup
    // prepassShift columns to the right. Outside it the camera moves it
    // taaCameraShift columns. Past the right edge the history is off screen,
    // so the pixel keeps the new frame.
    const auto blended = [](uint32_t column, uint32_t row, float shift) {
        return (1.F - taaBlend) *
                   rampAt(column + static_cast<uint32_t>(shift)) +
               taaBlend * checkerAt(column, row);
    };
    const std::array<Probe1, 4> probes{ {
        { 64, rowUnderTest, blended(64, rowUnderTest, prepassShift),
          "velocity" },
        { 30, rowUnderTest, blended(30, rowUnderTest, prepassShift),
          "velocity" },
        { 5, rowUnderTest, blended(5, rowUnderTest, taaCameraShift), "camera" },
        { 120, rowUnderTest, checkerAt(120, rowUnderTest), "off screen" },
    } };
    for (const Probe1& probe : probes) {
        if (!ok) {
            break;
        }
        const float actual = resultAt(result, probe.column, probe.row);
        if (std::abs(actual - probe.expected) > halfTolerance) {
            spdlog::warn("TAA {} ({}, {}) is {}, expected {}", probe.what,
                         probe.column, probe.row, actual, probe.expected);
            ok = false;
        }
    }
    spdlog::info("TAA check: resolve {}", ok ? "ok" : "FAILED");
    return ok;
}

// The present pass shows a column of rows 0, 2, 4 ... from the bottom up, in
// both targets.
bool checkPresent(VkDevice device, GpuMemory& memory,
                  const std::vector<ShaderModule>& shaders,
                  VkPipelineCache                  cache) {
    constexpr uint32_t rows = targetSide;
    Image ramp = memory.createImage({ 1, rows }, VK_FORMAT_R8G8B8A8_UNORM);
    std::vector<std::byte> bytes(rows * texelBytes);
    for (uint32_t row = 0; row < rows; row++) {
        const auto level = static_cast<std::byte>(row * presentSlope);
        for (size_t channel = 0; channel < 3; channel++) {
            bytes[row * texelBytes + channel] = level;
        }
        bytes[row * texelBytes + 3] = std::byte{ 255 };
    }
    memory.upload(ramp, bytes);
    VkSampler sampler = makeSampler(device, VK_FILTER_NEAREST);

    bool       ok = false;
    const auto present =
        taaPresentDraw(shaders, { { "historyTex", { &ramp, sampler } } });
    if (present) {
        constexpr uint32_t lowRow  = 10;
        constexpr uint32_t highRow = 100;
        constexpr int margin = 2;  // the dither moves a value by half a step
        const auto    level  = [](uint32_t row) {
            return static_cast<uint8_t>(row * presentSlope);
        };
        const std::array<Probe, 2> probes{ {
            { 64,
              lowRow,
              { level(lowRow), level(lowRow), level(lowRow), 255 },
              margin },
            { 64,
              highRow,
              { level(highRow), level(highRow), level(highRow), 255 },
              margin },
        } };
        ok = checkDraw(device, memory, std::span(&*present, 1), "TAA present",
                       probes, cache);
    }
    vkDestroySampler(device, sampler, nullptr);
    memory.destroy(ramp);
    return ok;
}

}  // namespace

bool checkTaa(VkDevice device, GpuMemory& memory,
              const std::vector<ShaderModule>& shaders, VkPipelineCache cache) {
    const bool resolved = checkResolve(device, memory, shaders, cache);
    const bool present  = checkPresent(device, memory, shaders, cache);
    return resolved && present;
}

}  // namespace skeleton
