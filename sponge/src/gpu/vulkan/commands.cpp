#include "gpu/commands.hpp"

#include "gpu/vulkan/drawstate.hpp"
#include "gpu/vulkan/dynamicstate.hpp"
#include "gpu/vulkan/targets.hpp"
#include "gpu/vulkan/vulkan.hpp"

#include <string>

namespace sponge::gpu {

namespace {

// Written by every call below, and read by currentState(). Render thread only.
PipelineState current;

vulkan::Rect viewport;
vulkan::Rect scissor;

}  // namespace

namespace vulkan {

Rect currentViewport() {
    return viewport;
}

void recordDynamicState() {
    const auto& pass = state().pass;
    if (pass.commands == VK_NULL_HANDLE) {
        return;
    }

    const auto extentWidth  = static_cast<int32_t>(pass.extent.width);
    const auto extentHeight = static_cast<int32_t>(pass.extent.height);
    Rect       area         = viewport;
    if (area.width == 0 || area.height == 0) {
        area = { 0, 0, extentWidth, extentHeight };
    }

    VkViewport rectangle{};
    rectangle.x        = static_cast<float>(area.x);
    rectangle.width    = static_cast<float>(area.width);
    rectangle.minDepth = 0.F;
    rectangle.maxDepth = 1.F;
    if (pass.flip == PassFlip::Flipped) {
        rectangle.y      = static_cast<float>(area.y + area.height);
        rectangle.height = -static_cast<float>(area.height);
    } else {
        rectangle.y      = static_cast<float>(area.y);
        rectangle.height = static_cast<float>(area.height);
    }
    vkCmdSetViewport(pass.commands, 0, 1, &rectangle);

    const Rect cut =
        current.scissorTest ? scissor : Rect{ 0, 0, extentWidth, extentHeight };
    VkRect2D box{ { cut.x, cut.y },
                  { static_cast<uint32_t>(cut.width),
                    static_cast<uint32_t>(cut.height) } };
    vkCmdSetScissor(pass.commands, 0, 1, &box);
}

}  // namespace vulkan

PipelineState currentState() {
    return current;
}

// The pipelines read the state when a draw needs one. A front face flip for a
// flipped pass belongs there.
void apply(const PipelineState& state) {
    const bool scissorChanged = current.scissorTest != state.scissorTest;
    current                   = state;
    vulkan::drawState().colorMasks.fill(vulkan::allChannels);
    if (scissorChanged) {
        vulkan::recordDynamicState();
    }
}

void setViewport(const int32_t x, const int32_t y, const int32_t width,
                 const int32_t height) {
    viewport = { x, y, width, height };
    vulkan::recordDynamicState();
}

void clearColor() {
    const auto& s = vulkan::state();
    if (s.pass.commands == VK_NULL_HANDLE) {
        return;
    }
    vulkan::clearColorAttachment(s.pass.framebuffer, 0, s.clearColor);
}

void bindTexture(const uint32_t unit, const TextureHandle texture) {
    auto& textures = vulkan::drawState().textures;
    if (unit < textures.size()) {
        textures[unit] = texture.id;
    }
}

void setDepth(const DepthFunc func, const bool write) {
    current.depthFunc  = func;
    current.depthWrite = write;
}

void setDepthFunc(const DepthFunc func) {
    current.depthFunc = func;
}

void setDepthTest(const bool enabled) {
    current.depthTest = enabled;
}

void setDepthWrite(const bool enabled) {
    current.depthWrite = enabled;
}

void setBlend(const bool enabled) {
    current.blend = enabled;
}

void setBlendMode(const BlendMode mode) {
    current.blendMode = mode;
}

void setCullFace(const bool enabled) {
    current.cull = enabled ? CullMode::Back : CullMode::None;
}

void setFrontFace(const FrontFace frontFace) {
    current.frontFace = frontFace;
}

void setColorMask(const bool enabled) {
    current.colorWrite = enabled;
    vulkan::drawState().colorMasks.fill(vulkan::allChannels);
}

void setAttachmentColorMask(const uint32_t attachment, const bool red,
                            const bool green, const bool blue,
                            const bool alpha) {
    auto& masks = vulkan::drawState().colorMasks;
    if (attachment >= masks.size()) {
        return;
    }
    masks[attachment] =
        static_cast<uint8_t>((red ? VK_COLOR_COMPONENT_R_BIT : 0) |
                             (green ? VK_COLOR_COMPONENT_G_BIT : 0) |
                             (blue ? VK_COLOR_COMPONENT_B_BIT : 0) |
                             (alpha ? VK_COLOR_COMPONENT_A_BIT : 0));
}

void setAlphaBlend(const bool enabled) {
    if (enabled) {
        setBlendMode(BlendMode::AlphaOver);
    }
    setBlend(enabled);
}

void setScissor(const int32_t x, const int32_t y, const int32_t width,
                const int32_t height) {
    current.scissorTest = true;
    scissor             = { x, y, width, height };
    vulkan::recordDynamicState();
}

void disableScissor() {
    current.scissorTest = false;
    vulkan::recordDynamicState();
}

// The frame is one command buffer and one submit, so there is nothing to hand
// to the GPU before the end of the frame. Starting the GPU on the prepass
// early needs a second command buffer and a semaphore. The ceiling: the GPU
// starts after the CPU has recorded the whole frame.
void flush() {}

void waitIdle() {
    vkDeviceWaitIdle(vulkan::state().device.device);
}

uint64_t currentFrame() {
    return vulkan::state().frameNumber;
}

bool frameFinished(const uint64_t frame) {
    const auto& s = vulkan::state();
    if (frame >= s.frameNumber) {
        return false;
    }
    // The slot of an older frame is reused by now, and starting this frame
    // waited for its fence.
    if (s.frameNumber - frame >= vulkan::framesInFlight) {
        return true;
    }
    return vkGetFenceStatus(s.device.device,
                            s.frames[frame % vulkan::framesInFlight].fence) ==
           VK_SUCCESS;
}

namespace {

// The debug utils extension is on only when the instance asked for it.
template <typename Function>
Function debugUtilsFunction(const char* name) {
    return reinterpret_cast<Function>(
        vkGetInstanceProcAddr(vulkan::state().instance.instance, name));
}

}  // namespace

void pushGroup(const std::string_view name) {
    static const auto begin =
        debugUtilsFunction<PFN_vkCmdBeginDebugUtilsLabelEXT>(
            "vkCmdBeginDebugUtilsLabelEXT");
    if (begin == nullptr) {
        return;
    }
    const std::string    label(name);
    VkDebugUtilsLabelEXT info{ VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT };
    info.pLabelName = label.c_str();
    begin(vulkan::frameCommands(), &info);
}

void popGroup() {
    static const auto end = debugUtilsFunction<PFN_vkCmdEndDebugUtilsLabelEXT>(
        "vkCmdEndDebugUtilsLabelEXT");
    if (end == nullptr) {
        return;
    }
    end(vulkan::frameCommands());
}

}  // namespace sponge::gpu
