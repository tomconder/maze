#include "framecheck.hpp"

#include "drawscene.hpp"
#include "rendercheck.hpp"
#include "samples.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <cstring>
#include <vector>

namespace skeleton {

namespace {

constexpr uint32_t slots           = 2;
constexpr uint32_t batchedRounds   = 4;
constexpr uint32_t pipelinedFrames = 16;
constexpr uint32_t hiddenPeriod    = 2;
constexpr uint64_t fenceTimeout    = 5'000'000'000;
constexpr uint32_t probeX          = 64;
constexpr uint32_t probeRow        = 25;
constexpr int      colorStep       = 37;  // co-prime with 256: no repeat soon
constexpr int      channelCount    = 3;
constexpr int      colorMargin1    = 1;

// A colour for a frame number, with 8 bit exact channels.
Color colorFor(uint32_t frame) {
    Color color{};
    for (int channel = 0; channel < channelCount; channel++) {
        color[channel] =
            static_cast<uint8_t>((frame + 1) * colorStep * (channel + 1) % 256);
    }
    color[3] = 255;
    return color;
}

struct Slot {
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    VkFence         fence         = VK_NULL_HANDLE;
    Image           target;
    Buffer          copy;
    Color           expected{};
    bool            inFlight = false;
};

class FrameCheck {
public:
    FrameCheck(VkDevice device, GpuMemory& memory, const Draw& draw,
               VkPipelineCache cache) :
        device_(device),
        memory_(memory),
        draw_(draw),
        scene_(device, memory, withColor(draw), targetFormat,
               RenderTarget::Offscreen, cache, slots) {
        VkCommandPoolCreateInfo poolInfo{
            VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO
        };
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = memory.queueFamily();
        vkCreateCommandPool(device, &poolInfo, nullptr, &pool_);
        for (Slot& slot : slotState_) {
            VkCommandBufferAllocateInfo allocate{
                VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO
            };
            allocate.commandPool        = pool_;
            allocate.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocate.commandBufferCount = 1;
            vkAllocateCommandBuffers(device, &allocate, &slot.commandBuffer);
            VkFenceCreateInfo fenceInfo{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
            vkCreateFence(device, &fenceInfo, nullptr, &slot.fence);
            slot.target =
                memory.createImage({ targetSide, targetSide }, targetFormat);
            slot.copy =
                memory.createBuffer(targetSide * targetSide * texelBytes,
                                    VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                        VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                    MemoryKind::DeviceLocal);
        }
    }

    ~FrameCheck() {
        vkDeviceWaitIdle(device_);
        for (Slot& slot : slotState_) {
            vkDestroyFence(device_, slot.fence, nullptr);
            memory_.destroy(slot.target);
            memory_.destroy(slot.copy);
        }
        vkDestroyCommandPool(device_, pool_, nullptr);
    }
    FrameCheck(const FrameCheck&)            = delete;
    FrameCheck& operator=(const FrameCheck&) = delete;

    [[nodiscard]] bool valid() const {
        return scene_.valid();
    }

    // Writes the colour of `frame` into the slice of `slot` and records the
    // slot's commands. Does not submit.
    void prepare(uint32_t slot, uint32_t frame) {
        Slot& state = slotState_[slot];
        // Every other pair of frames the vertices collapse to nothing, so the
        // frame draws no quad and shows the clear colour.
        const bool  hidden = (frame / hiddenPeriod) % 2 == 1;
        const Color shown  = colorFor(frame);
        for (int channel = 0; channel < channelCount; channel++) {
            color_[channel] = static_cast<float>(shown[channel]) / 255.F;
        }
        color_[3]      = 1.F;
        state.expected = hidden ? Color{} : shown;
        const std::vector<float> collapsed(draw_.vertices.size(), 0.F);
        scene_.updateVertices(slot, hidden ? collapsed : draw_.vertices);
        scene_.update(slot);
        record(slot);
    }

    void submit(uint32_t slot) {
        Slot& state = slotState_[slot];
        vkResetFences(device_, 1, &state.fence);
        VkCommandBufferSubmitInfo commands{
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO
        };
        commands.commandBuffer = state.commandBuffer;
        VkSubmitInfo2 submitInfo{ VK_STRUCTURE_TYPE_SUBMIT_INFO_2 };
        submitInfo.commandBufferInfoCount = 1;
        submitInfo.pCommandBufferInfos    = &commands;
        vkQueueSubmit2(memory_.queue(), 1, &submitInfo, state.fence);
        state.inFlight = true;
    }

    // Waits for the slot and compares the rectangle colour with the colour
    // that was written for it.
    bool finish(uint32_t slot) {
        Slot& state = slotState_[slot];
        if (!state.inFlight) {
            return true;
        }
        vkWaitForFences(device_, 1, &state.fence, VK_TRUE, fenceTimeout);
        state.inFlight = false;

        std::vector<std::byte> pixels(targetSide * targetSide * texelBytes);
        memory_.download(state.copy, pixels);
        for (size_t channel = 0; channel < texelBytes; channel++) {
            const int actual = std::to_integer<int>(
                pixels[(probeRow * targetSide + probeX) * texelBytes +
                       channel]);
            if (std::abs(actual - state.expected[channel]) > colorMargin1) {
                spdlog::warn("Frame slot {}: channel {} is {}, expected {}",
                             slot, channel, actual, state.expected[channel]);
                return false;
            }
        }
        return true;
    }

private:
    // The draw with a colour that the check changes between frames.
    Draw withColor(Draw draw) {
        draw.writeBlock = [inner = draw.writeBlock, this](
                              const ReflectedBinding& block, std::byte* data) {
            return inner(block, data) &&
                   setMember(block, data, "color", color_.data(),
                             sizeof(color_));
        };
        return draw;
    }

    void record(uint32_t slot) {
        Slot& state = slotState_[slot];
        vkResetCommandBuffer(state.commandBuffer, 0);
        VkCommandBufferBeginInfo begin{
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO
        };
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(state.commandBuffer, &begin);

        const auto barrier = [&](VkPipelineStageFlags2 srcStage,
                                 VkAccessFlags2 srcAccess, VkImageLayout from,
                                 VkImageLayout         to,
                                 VkPipelineStageFlags2 dstStage,
                                 VkAccessFlags2        dstAccess) {
            const VkImageMemoryBarrier2 image = layoutBarrier(
                state.target.image, VK_IMAGE_ASPECT_COLOR_BIT, 1, from, to,
                srcStage, srcAccess, dstStage, dstAccess);
            VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
            dependency.imageMemoryBarrierCount = 1;
            dependency.pImageMemoryBarriers    = &image;
            vkCmdPipelineBarrier2(state.commandBuffer, &dependency);
        };
        barrier(VK_PIPELINE_STAGE_2_NONE, 0, VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

        VkRenderingAttachmentInfo attachment{
            VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
        };
        attachment.imageView   = state.target.view;
        attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachment.loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
        const VkExtent2D extent{ targetSide, targetSide };
        VkRenderingInfo  rendering{ VK_STRUCTURE_TYPE_RENDERING_INFO };
        rendering.renderArea           = { { 0, 0 }, extent };
        rendering.layerCount           = 1;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments    = &attachment;
        vkCmdBeginRendering(state.commandBuffer, &rendering);
        scene_.record(state.commandBuffer, extent, slot);
        vkCmdEndRendering(state.commandBuffer);

        barrier(VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferImageCopy region{};
        region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        region.imageExtent      = { targetSide, targetSide, 1 };
        vkCmdCopyImageToBuffer(state.commandBuffer, state.target.image,
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               state.copy.buffer, 1, &region);
        vkEndCommandBuffer(state.commandBuffer);
    }

    VkDevice                device_;
    GpuMemory&              memory_;
    Draw                    draw_;
    std::array<float, 4>    color_{};
    DrawScene               scene_;
    VkCommandPool           pool_ = VK_NULL_HANDLE;
    std::array<Slot, slots> slotState_{};
};

}  // namespace

bool checkFrames(VkDevice device, GpuMemory& memory,
                 const std::vector<ShaderModule>& shaders,
                 VkPipelineCache                  cache) {
    const auto quad = quadDraw(shaders, { targetSide, targetSide }, redColor);
    if (!quad) {
        return false;
    }
    FrameCheck check(device, memory, *quad, cache);
    if (!check.valid()) {
        return false;
    }

    // Both slots are written before either one runs.
    bool     batched = true;
    uint32_t frame   = 0;
    for (uint32_t round = 0; round < batchedRounds; round++) {
        for (uint32_t slot = 0; slot < slots; slot++) {
            check.prepare(slot, frame++);
        }
        for (uint32_t slot = 0; slot < slots; slot++) {
            check.submit(slot);
        }
        for (uint32_t slot = 0; slot < slots; slot++) {
            batched = check.finish(slot) && batched;
        }
    }
    spdlog::info("Frame check: both slots written first {}",
                 batched ? "ok" : "FAILED");

    // A slot is reused when its fence has signalled.
    bool pipelined = true;
    for (uint32_t i = 0; i < pipelinedFrames; i++) {
        const uint32_t slot = i % slots;
        pipelined           = check.finish(slot) && pipelined;
        check.prepare(slot, frame++);
        check.submit(slot);
    }
    for (uint32_t slot = 0; slot < slots; slot++) {
        pipelined = check.finish(slot) && pipelined;
    }
    spdlog::info("Frame check: pipelined {}", pipelined ? "ok" : "FAILED");
    return batched && pipelined;
}

}  // namespace skeleton
