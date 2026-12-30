#pragma once

#include "app/requestqueue.hpp"
#include "gpu/context.hpp"
#include "gpu/rendererapi.hpp"
#include "imgui/glfwmanager.hpp"
#include "imgui/noopmanager.hpp"
#include "input/inputmanager.hpp"
#include "layer/layer.hpp"
#include "layer/layerstack.hpp"
#include "logging/log.hpp"
#include "platform/glfw/core/window.hpp"
#include "thread/worker.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace sponge::app {
struct ApplicationSpecification {
    std::string_view          name   = "Sponge";
    uint32_t                  width  = 1600;
    uint32_t                  height = 900;
    sponge::core::DisplayMode displayMode =
        sponge::core::DisplayMode::FullScreen;
    bool vsync     = true;
    bool decorated = true;
    // False leaves the window hidden, for a capture run nobody watches.
    bool visible = true;
    // Cap the frame rate while the window is unfocused. A capture run turns
    // it off so its timings do not depend on which window has focus.
    bool throttleInBackground = true;
    // Most frames a second the loop runs, where 0 means no cap.
    uint32_t frameRateCap = 0;
};

class Application {
public:
    explicit Application(ApplicationSpecification specification);

    virtual ~Application();

    virtual bool start();

    virtual void shutdown();

    virtual bool onUserCreate();

    virtual bool onUserUpdate(double elapsedTime);

    virtual bool onUserDestroy();

    virtual void onEvent(event::Event& event);

    void onImGuiRender() const;

    void pushOverlay(const std::shared_ptr<layer::Layer>& layer) const;

    void pushLayer(const std::shared_ptr<layer::Layer>& layer) const;

    void setDisplayMode(sponge::core::DisplayMode mode);

    void setResolution(uint32_t width, uint32_t height);

    static std::vector<sponge::core::Resolution> getAvailableResolutions();

    sponge::core::DisplayMode getDisplayMode() const {
        return displayMode;
    }

    layer::LayerStack* getLayerStack() const {
        return layerStack.get();
    }

    bool hasVerticalSync() const {
        return vsync;
    }

    void setVerticalSync(bool val);

    // Thread-safe request to change vsync from a non-main thread (e.g. a
    // render-thread layer). hasVerticalSync() reflects the new value at once,
    // and the swapchain changes on the render thread.
    void requestVerticalSync(bool val);

    // Thread-safe, because the main loop reads it each frame. 0 removes the
    // cap.
    void setFrameRateCap(const uint32_t fps) {
        frameRateCap.store(fps, std::memory_order_relaxed);
    }

    [[nodiscard]] uint32_t getFrameRateCap() const {
        return frameRateCap.load(std::memory_order_relaxed);
    }

    // Refresh rate of the primary monitor in Hz, or 0 if unknown. Call after
    // start(), from the main thread.
    [[nodiscard]] static uint32_t getRefreshRate();

    void setMouseVisible(bool value) const;

    // Thread-safe request to change mouse visibility from a non-main thread
    // (e.g. a render-thread layer). Applied on the main thread, which owns
    // the GLFW window.
    void requestMouseVisible(bool value);

    void centerMouse();

    // Thread-safe. The render thread sets the viewport at the start of its
    // next frame.
    void setPendingViewport(int32_t w, int32_t h);

    static Application& get() {
        return *instance;
    }

    std::shared_ptr<platform::glfw::core::Window> getWindow() const {
        return window;
    }

    input::InputManager& getInputManager() {
        return inputManager;
    }
    const input::InputManager& getInputManager() const {
        return inputManager;
    }
    std::pair<float, float> getMousePosition() const;

    virtual void run();

    bool isEventHandledByImGui() const {
        return imguiManager.isEventHandled();
    }

    // Wall time of each part of the frame loop in microseconds, for the last
    // frame that finished it. Each field has one writer thread. Use these to
    // find which thread sets the frame rate.
    struct LoopTimes {
        // Render thread: the whole render task, and the buffer swap in it.
        std::atomic<uint32_t> renderTaskUs{ 0 };
        std::atomic<uint32_t> flipUs{ 0 };
        // Render thread: the update calls (onUserUpdate and each layer's
        // onUpdate), and the CPU recording: the rest of the task without the
        // swap and without the two waits below. A layer that draws in
        // onUpdate has that GPU recording counted as update.
        std::atomic<uint32_t> updateUs{ 0 };
        std::atomic<uint32_t> recordUs{ 0 };
        // Render thread: time blocked for the GPU to free the frame slot and
        // for the swapchain image, both inside the task before the swap, and
        // the submit and present, which are part of flipUs.
        std::atomic<uint32_t> fenceWaitUs{ 0 };
        std::atomic<uint32_t> acquireWaitUs{ 0 };
        std::atomic<uint32_t> presentUs{ 0 };
        // Render thread: the draws of the frame, the time preparing them, and
        // inside that the time pushing their descriptors.
        std::atomic<uint32_t> drawPrepareUs{ 0 };
        std::atomic<uint32_t> drawPushUs{ 0 };
        std::atomic<uint32_t> drawCalls{ 0 };
        // GPU clock, not wall time, of a frame about two frames old: first
        // command to last, and the gap from the end of the frame before.
        std::atomic<uint32_t> gpuFrameUs{ 0 };
        std::atomic<uint32_t> gpuIdleUs{ 0 };
        // Main thread: time blocked waiting for the render task.
        std::atomic<uint32_t> waitRenderUs{ 0 };
    };
    LoopTimes loopTimes;

private:
    // Render thread.
    bool renderFrame();
    void drawLayers(double                               elapsed,
                    std::chrono::steady_clock::duration& update);

    // Main thread, in run().
    void primeFrame();
    void applyDisplayMode();
    void applyResolution(uint32_t width, uint32_t height);
    void limitFrameRate(
        GLFWwindow*                            glfwWindow,
        std::chrono::steady_clock::time_point& lastFrameStart) const;
    void stopThreads();
    void startThreads();
    bool runFrame(GLFWwindow*                            glfwWindow,
                  std::chrono::steady_clock::time_point& lastFrameStart);

    std::string_view                  appName = "undefined";
    std::unique_ptr<gpu::Context>     graphics;
    std::unique_ptr<gpu::RendererAPI> renderer;

    std::shared_ptr<platform::glfw::core::Window> window;

    sponge::core::DisplayMode displayMode = sponge::core::DisplayMode::Windowed;
    // The mode the OS window is in; only the main loop writes it.
    sponge::core::DisplayMode appliedDisplayMode =
        sponge::core::DisplayMode::Windowed;
    bool    vsync = true;
    int32_t prevH = 0;
    int32_t prevW = 0;

    std::unique_ptr<layer::LayerStack> layerStack;

    ApplicationSpecification appSpec;

    // One render thread, which runs game logic and then owns the
    // GPU work.
    thread::Worker renderThread;

    input::InputManager inputManager;

    // Elapsed time for render-thread layers. The main thread writes it and the
    // render thread reads it.
    double renderElapsedTime{ 0.0 };

    // Render thread only: set once it has taken the GPU context.
    bool gpuProfilerContextCreated = false;

    // Signals quit from a render-thread layer back to the main loop.
    std::atomic<bool> renderThreadQuit{ false };

    // Calls from other threads that must run on the main thread, which owns
    // the GLFW window. glfwSetWindowMonitor deadlocks on Windows from any other
    // thread, because the Win32 message pump runs only on the main thread.
    sponge::app::RequestQueue mainThreadRequests;

    // Calls from other threads that must run on the render thread, which owns
    // the GPU context.
    sponge::app::RequestQueue renderThreadRequests;

    std::atomic<uint32_t> frameRateCap{ 0 };

    static Application* instance;

#ifdef ENABLE_IMGUI
    imgui::GLFWManager imguiManager;
#else
    imgui::NoopManager imguiManager;
#endif
};

// implemented by the client
std::unique_ptr<Application> createApplication(int argc, char** argv);

}  // namespace sponge::app
