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

    // Release the GPU context from the calling thread; call before starting
    // the render thread. Vulkan has no current context: it does nothing.
    void release(void* window) const;

    // Make the GPU context current on the calling thread.
    void makeCurrent(void* window) const;

    // Whether a frame waits for the display. Call it on the render thread.
    void setVerticalSync(VerticalSync mode) const;

    // Presents the frame.
    void flip(void* window) const;
};

}  // namespace sponge::gpu
