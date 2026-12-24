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
};

}  // namespace sponge::gpu
