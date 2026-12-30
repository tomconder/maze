#pragma once

#include <cstdint>

struct GLFWwindow;

namespace sponge::gpu {

enum class VerticalSync : uint8_t { Off, On };

class Context final {
public:
    // Sets the window hints, so build it before the window.
    Context();
    ~Context();

    Context(const Context&)            = delete;
    Context& operator=(const Context&) = delete;

    void init(GLFWwindow* window) const;

    // Whether a frame waits for the display. Call it on the render thread.
    void setVerticalSync(VerticalSync mode) const;

    // Presents the frame.
    void flip(void* window) const;

    // Time the render thread spent blocked, in microseconds, since the last
    // call: for the GPU to free the frame slot, for the swapchain image, and
    // in the submit and present of the frame. All 0 in a build without
    // ENABLE_CAPTURE.
    struct WaitTimes {
        uint32_t fenceUs   = 0;
        uint32_t acquireUs = 0;
        uint32_t presentUs = 0;
    };
    WaitTimes takeWaitTimes() const;

    // The draws the render thread recorded since the last call, and the time in
    // microseconds it spent preparing them: the pipeline lookup, the uniform
    // upload and the descriptor push. pushUs is the part of prepareUs spent
    // pushing descriptors. Both times are 0 in a build without ENABLE_CAPTURE.
    struct DrawTimes {
        uint32_t draws     = 0;
        uint32_t prepareUs = 0;
        uint32_t pushUs    = 0;
    };
    DrawTimes takeDrawTimes() const;

    // GPU clock times of the newest finished frame, in ms, which is about two
    // frames old. span runs from the first command of the frame to the last,
    // so it holds everything the frame drew, including a stall on the
    // swapchain image. idle is the time from the end of the frame before to
    // the start of this one. Both are 0 in a build without ENABLE_CAPTURE.
    struct GpuFrameTimes {
        double spanMs = 0.;
        double idleMs = 0.;
    };
    GpuFrameTimes gpuFrameTimes() const;
};

}  // namespace sponge::gpu
