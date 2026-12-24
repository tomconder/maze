#include "imguicheck.hpp"

#include "imguilayer.hpp"
#include "rendercheck.hpp"

#include <spdlog/spdlog.h>
#include <imgui.h>

#include <array>
#include <vector>

namespace skeleton {

namespace {

constexpr uint32_t imageCount    = 2;
constexpr uint32_t frames        = 2;
constexpr float    rectLeftX     = 16.F;
constexpr float    rectTopY      = 10.F;
constexpr float    rectRightX    = 80.F;
constexpr float    rectBottomY   = 50.F;
constexpr float    textX         = 20.F;
constexpr float    textY         = 70.F;
constexpr uint32_t textRows      = 16;
constexpr uint32_t textColumns   = 100;
constexpr uint32_t minTextPixels = 30;
constexpr uint32_t litChannel    = 128;

void drawUi() {
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    list->AddRectFilled({ rectLeftX, rectTopY }, { rectRightX, rectBottomY },
                        IM_COL32(255, 0, 0, 255));
    list->AddText({ textX, textY }, IM_COL32(255, 255, 255, 255), "Maze");
}

bool renderFrame(ImGuiLayer& layer, GpuMemory& memory, const Image& target,
                 std::vector<std::byte>& pixels) {
    const VkExtent2D extent{ targetSide, targetSide };
    layer.newFrame(extent);
    drawUi();
    memory.submitAndWait([&](VkCommandBuffer commandBuffer) {
        const VkImageMemoryBarrier2 toWrite = layoutBarrier(
            target.image, VK_IMAGE_ASPECT_COLOR_BIT, 1,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_NONE, 0,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers    = &toWrite;
        vkCmdPipelineBarrier2(commandBuffer, &dependency);

        VkRenderingAttachmentInfo color{
            VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
        };
        color.imageView        = target.view;
        color.imageLayout      = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp           = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp          = VK_ATTACHMENT_STORE_OP_STORE;
        color.clearValue.color = { { 0.F, 0.F, 0.F, 1.F } };
        VkRenderingInfo rendering{ VK_STRUCTURE_TYPE_RENDERING_INFO };
        rendering.renderArea           = { { 0, 0 }, extent };
        rendering.layerCount           = 1;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments    = &color;
        vkCmdBeginRendering(commandBuffer, &rendering);
        layer.record(commandBuffer);
        vkCmdEndRendering(commandBuffer);

        const VkImageMemoryBarrier2 toRead =
            layoutBarrier(target.image, VK_IMAGE_ASPECT_COLOR_BIT, 1,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                          VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        dependency.pImageMemoryBarriers = &toRead;
        vkCmdPipelineBarrier2(commandBuffer, &dependency);
    });
    pixels.resize(targetSide * targetSide * texelBytes);
    memory.download(target, pixels);
    return true;
}

// Memory row 0 is the top of the display for ImGui.
Color pixelAt(const std::vector<std::byte>& pixels, uint32_t x, uint32_t row) {
    Color color{};
    for (size_t channel = 0; channel < texelBytes; channel++) {
        color[channel] = std::to_integer<uint8_t>(
            pixels[(row * targetSide + x) * texelBytes + channel]);
    }
    return color;
}

bool checkPixels(const std::vector<std::byte>& pixels, uint32_t frame) {
    // The rectangle: its middle is red, and the row under its bottom edge is
    // not. The top of the display is the first row, so the rectangle is in the
    // top half.
    const Color inside = pixelAt(pixels, 40, 30);
    const Color below  = pixelAt(pixels, 40, 60);
    bool        ok     = inside[0] == 255 && inside[1] == 0 && inside[2] == 0;
    ok                 = ok && below[0] == 0;

    // The text: some pixels in its box are lit, which needs the font texture.
    uint32_t lit = 0;
    for (uint32_t row = static_cast<uint32_t>(textY);
         row < static_cast<uint32_t>(textY) + textRows; row++) {
        for (uint32_t x = static_cast<uint32_t>(textX);
             x < static_cast<uint32_t>(textX) + textColumns; x++) {
            if (pixelAt(pixels, x, row)[0] >= litChannel) {
                lit++;
            }
        }
    }
    ok = ok && lit >= minTextPixels;
    spdlog::info("ImGui check: frame {} rectangle {} {} {}, {} text pixels {}",
                 frame, inside[0], inside[1], inside[2], lit,
                 ok ? "ok" : "FAILED");
    return ok;
}

}  // namespace

bool checkImGui(VkInstance instance, VkPhysicalDevice physical, VkDevice device,
                GpuMemory& memory, VkPipelineCache cache) {
    ImGuiLayer layer(nullptr, instance, physical, device, memory.queueFamily(),
                     memory.queue(), targetFormat, imageCount, cache);
    Image target = memory.createImage({ targetSide, targetSide }, targetFormat);
    bool  ok     = true;
    std::vector<std::byte> pixels;
    for (uint32_t frame = 0; frame < frames; frame++) {
        ok = renderFrame(layer, memory, target, pixels) &&
             checkPixels(pixels, frame) && ok;
    }
    vkDeviceWaitIdle(device);
    memory.destroy(target);
    return ok;
}

}  // namespace skeleton
