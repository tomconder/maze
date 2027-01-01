#pragma once

// The Vulkan objects every class in gpu/vulkan shares. Only gpu/vulkan includes
// this header.

#include <vulkan/vulkan.h>
#include <VkBootstrap.h>

// vcpkg installs the header under vma/ on Windows and at the top on Linux.
#if __has_include(<vma/vk_mem_alloc.h>)
#include <vma/vk_mem_alloc.h>
#else
#include <vk_mem_alloc.h>
#endif

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <vector>

struct GLFWwindow;

namespace sponge::gpu::vulkan {

// The version the instance, the device and every library are given. Later
// features come from extensions.
inline constexpr uint32_t apiVersion = VK_API_VERSION_1_2;

// Frame slots: the frame the CPU is recording and the one before it, which the
// GPU may still run. Recording frame N waits for the fence of frame N-2, which
// last used the same slot.
inline constexpr uint32_t framesInFlight = 2;

struct FrameSlot {
    VkCommandPool   pool          = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    VkFence         fence         = VK_NULL_HANDLE;
    VkSemaphore     acquired      = VK_NULL_HANDLE;
};

struct Swapchain {
    vkb::Swapchain           handle;
    std::vector<VkImage>     images;
    std::vector<VkImageView> views;
    // One present semaphore per swapchain image: the presentation engine can
    // still hold the semaphore of an image when the next frame in flight
    // starts.
    std::vector<VkSemaphore> presentable;
};

// The image of a pass is upright with a negative height viewport. An offscreen
// pass uses the viewport as it is.
enum class PassFlip : uint8_t { None, Flipped };

// The pass that is open. Its commands are null between passes.
struct ActivePass {
    VkCommandBuffer commands = VK_NULL_HANDLE;
    PassFlip        flip     = PassFlip::None;
    VkExtent2D      extent{};
    // The framebuffer id of the pass. 0 is the swapchain image.
    uint32_t framebuffer = 0;
    // The formats of the attachments, which a pipeline is made for.
    std::array<VkFormat, 4> colors{};
    uint32_t                colorCount = 0;
    VkFormat                depth      = VK_FORMAT_UNDEFINED;
};

struct State {
    GLFWwindow* window = nullptr;
    // The queue is used by the render thread and by uploads.
    std::mutex    queueMutex;
    vkb::Instance instance;
    VkSurfaceKHR  surface = VK_NULL_HANDLE;
    vkb::Device   device;
    // Holds the extension functions, which the loader does not export.
    vkb::DispatchTable                    dispatch;
    VkQueue                               queue       = VK_NULL_HANDLE;
    uint32_t                              queueFamily = 0;
    VmaAllocator                          allocator   = VK_NULL_HANDLE;
    Swapchain                             swapchain;
    std::array<FrameSlot, framesInFlight> frames;
    uint64_t                              frameNumber = 0;
    std::array<float, 4>                  clearColor{ 0.F, 0.F, 0.F, 1.F };
    // What the next swapchain is built with. A change marks it stale.
    VkPresentModeKHR presentMode    = VK_PRESENT_MODE_FIFO_KHR;
    bool             swapchainStale = false;
    bool             ready          = false;
    // The frame in the slot is open: its command buffer is recording.
    bool recording          = false;
    bool backbufferAcquired = false;
    bool backbufferWritten  = false;
    // The frame was submitted in parts and a part waited for the image.
    bool       acquireWaited = false;
    uint32_t   imageIndex    = 0;
    ActivePass pass;
    // GPU clock stamps at the first and last command of each frame slot, from
    // the pool and slot flags below. gpuFrame has the newest frame read. The
    // pool exists only in a build with ENABLE_CAPTURE, and without it gpuFrame
    // stays 0.
    VkQueryPool                      frameStamps = VK_NULL_HANDLE;
    std::array<bool, framesInFlight> frameStamped{};
    bool                             previousEndValid = false;
    uint64_t                         previousEnd      = 0;
    struct {
        double spanMs = 0.;
        double idleMs = 0.;
    } gpuFrame;
    // Time the render thread spent blocked since Context::takeWaitTimes().
    // Render thread only. Stays 0 in a build without ENABLE_CAPTURE.
    struct {
        std::chrono::nanoseconds fence{};
        std::chrono::nanoseconds acquire{};
        std::chrono::nanoseconds present{};
    } waits;
    // The draws since Context::takeDrawTimes(), and the time the render thread
    // spent preparing them and, inside that, pushing their descriptors.
    // Render thread only. The times stay 0 in a build without ENABLE_CAPTURE.
    struct {
        uint32_t                 count = 0;
        std::chrono::nanoseconds prepare{};
        std::chrono::nanoseconds push{};
    } draws;

    // Counts the times the descriptors that a command buffer holds stopped
    // being reusable: it started recording again, or a draw bound sets of
    // its own.
    uint64_t descriptorEpoch = 0;

    // Counts the changes to a resource that a descriptor can hold and that
    // no slot of drawState() shows: a layout change of an image, a write to a
    // dynamic buffer, a new buffer in a vertex array, and the destruction of
    // an image, a buffer or a vertex array. While the slots and this count
    // stay the same, a draw reuses the keys that the last draw made for its
    // textures and storage buffers, and the vertex and index buffers bound
    // for its vertex array. Any thread may add to it.
    std::atomic<uint64_t> bindingEpoch{ 0 };
};

State& state();

#ifdef ENABLE_CAPTURE
// Adds the time of its scope to a total.
class WaitTimer {
public:
    explicit WaitTimer(std::chrono::nanoseconds& total) : total(total) {}
    ~WaitTimer() {
        total += std::chrono::steady_clock::now() - start;
    }
    WaitTimer(const WaitTimer&)            = delete;
    WaitTimer& operator=(const WaitTimer&) = delete;

private:
    std::chrono::nanoseconds&             total;
    std::chrono::steady_clock::time_point start =
        std::chrono::steady_clock::now();
};
#else
// Only the capture report reads the wait times, so other builds take none.
class WaitTimer {
public:
    explicit WaitTimer(std::chrono::nanoseconds&) {}
};
#endif

// The command buffer of the frame. The first call of a frame waits for the
// slot and opens it. Render thread only.
VkCommandBuffer frameCommands();

// Opens a pass on the swapchain image and sets pass in the state. A clear value
// clears the image, no value keeps what the frame drew. Returns false when
// there is no image to draw to (a minimised window).
bool beginBackbufferRendering(const std::array<float, 4>* clear);
void endRendering();

// Submits the commands recorded so far and waits for the GPU, then goes on
// recording the same frame. For a read of the result. Call it with no pass
// open.
void flushFrame();

// Submits the frame and presents it.
void endFrame();

// Validation and performance messages so far. A Debug run that ends with more
// than 0 is a failed run.
uint32_t validationMessages();

}  // namespace sponge::gpu::vulkan
