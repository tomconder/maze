#define VMA_STATIC_VULKAN_FUNCTIONS  0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#define VMA_IMPLEMENTATION
#include "gpu/vulkan/vulkan.hpp"

#include "gpu/context.hpp"
#include "gpu/vulkan/drawstate.hpp"
#include "gpu/vulkan/images.hpp"
#include "gpu/vulkan/pipelines.hpp"
#include "gpu/vulkan/queries.hpp"
#include "gpu/vulkan/resources.hpp"
#include "gpu/vulkan/shadermodules.hpp"
#include "gpu/vulkan/targets.hpp"
#include "logging/log.hpp"

#include <GLFW/glfw3.h>
#include <fmt/format.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <utility>
#include <vector>

namespace sponge::gpu::vulkan {

namespace {

constexpr uint64_t fenceTimeout = UINT64_MAX;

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

// Two stamps for each frame slot: its first command and its last.
constexpr uint32_t stampsPerFrame = 2;

void writeFrameStamp(State& s, const VkCommandBuffer commands,
                     const uint32_t index) {
    s.dispatch.cmdWriteTimestamp2KHR(
        commands, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, s.frameStamps, index);
}

// Reads the frame that last used the slot, and opens the slot's stamps for
// this frame. The fence of the slot has signaled, so the results are ready.
// idleMs is the time from the end of the frame before to the start of this
// one.
void restartFrameStamps(State& s, const uint32_t slot,
                        const VkCommandBuffer commands) {
    if (s.frameStamps == VK_NULL_HANDLE) {
        return;
    }
    const uint32_t first = slot * stampsPerFrame;
    if (s.frameStamped[slot]) {
        // The value then the availability of each stamp.
        std::array<uint64_t, 4> data{};
        const VkResult          read = vkGetQueryPoolResults(
            s.device.device, s.frameStamps, first, stampsPerFrame, sizeof(data),
            data.data(), sizeof(uint64_t) * 2,
            VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if (read == VK_SUCCESS && data[1] != 0 && data[3] != 0) {
            s.gpuFrame.spanMs = timestampMs(data[0], data[2]);
            if (s.previousEndValid) {
                s.gpuFrame.idleMs = timestampMs(s.previousEnd, data[0]);
            }
            s.previousEnd      = data[2];
            s.previousEndValid = true;
        }
    } else {
        s.previousEndValid = false;
    }
    s.frameStamped[slot] = false;

    vkCmdResetQueryPool(commands, s.frameStamps, first, stampsPerFrame);
    writeFrameStamp(s, commands, first);
}

std::atomic<uint32_t> messageCount{ 0 };

VKAPI_ATTR VkBool32 VKAPI_CALL
    debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT      severity,
                  VkDebugUtilsMessageTypeFlagsEXT             type,
                  const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    // General messages come from the loader and other vendors' layers, so they
    // are logged but do not count.
    constexpr VkDebugUtilsMessageTypeFlagsEXT counted =
        VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
        VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    const uint32_t increment = (type & counted) != 0 ? 1 : 0;
    const char*    id        = data->pMessageIdName ? data->pMessageIdName : "";
    if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0) {
        SPONGE_GPU_ERROR("[{}] {}", id, data->pMessage);
        messageCount += increment;
        return VK_FALSE;
    }
    if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) != 0) {
        SPONGE_GPU_WARN("[{}] {}", id, data->pMessage);
        messageCount += increment;
    }
    return VK_FALSE;
}

State vulkanState;

[[noreturn]] void fail(const char* what, const std::string& reason) {
    SPONGE_GPU_CRITICAL("Vulkan: {}: {}", what, reason);
    fmt::print(stderr, "Error: Vulkan: {}: {}\n", what, reason);
    std::exit(EXIT_FAILURE);
}

VkImageMemoryBarrier2 imageBarrier(VkImage image, VkImageLayout from,
                                   VkImageLayout to, VkAccessFlags2 srcAccess,
                                   VkAccessFlags2 dstAccess) {
    VkImageMemoryBarrier2 barrier{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
    barrier.srcStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    barrier.srcAccessMask = srcAccess;
    barrier.dstStageMask  = to == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR ?
                                VK_PIPELINE_STAGE_2_NONE :
                                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    barrier.dstAccessMask = dstAccess;
    barrier.oldLayout     = from;
    barrier.newLayout     = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image               = image;
    barrier.subresourceRange    = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    return barrier;
}

void cmdBarrier(VkCommandBuffer              commandBuffer,
                const VkImageMemoryBarrier2& barrier) {
    VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers    = &barrier;
    state().dispatch.cmdPipelineBarrier2KHR(commandBuffer, &dependency);
}

bool createSwapchain(State& s, VkExtent2D extent, VkSwapchainKHR old,
                     Swapchain& out) {
    auto result =
        vkb::SwapchainBuilder(s.device)
            .set_desired_format(
                { VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR })
            .set_desired_present_mode(s.presentMode)
            .set_desired_extent(extent.width, extent.height)
            .set_old_swapchain(old)
            .add_image_usage_flags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                   VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
            .build();
    if (!result) {
        SPONGE_GPU_ERROR("Swapchain: {}", result.error().message());
        return false;
    }
    out.handle = result.value();
    out.images = out.handle.get_images().value();
    out.views  = out.handle.get_image_views().value();

    VkSemaphoreCreateInfo semaphoreInfo{
        VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO
    };
    out.presentable.resize(out.images.size());
    for (VkSemaphore& semaphore : out.presentable) {
        vkCreateSemaphore(s.device.device, &semaphoreInfo, nullptr, &semaphore);
    }
    return true;
}

void destroySwapchain(State& s, Swapchain& swapchain) {
    for (VkSemaphore semaphore : swapchain.presentable) {
        vkDestroySemaphore(s.device.device, semaphore, nullptr);
    }
    swapchain.handle.destroy_image_views(swapchain.views);
    vkb::destroy_swapchain(swapchain.handle);
    swapchain = {};
}

// Waits for the device to be idle, then replaces the swapchain. The old one is
// kept if the new one cannot be built. Stopgap: the wait stalls the GPU once
// per resize.
bool recreateSwapchain(State& s, VkExtent2D extent) {
    vkDeviceWaitIdle(s.device.device);
    Swapchain fresh;
    if (!createSwapchain(s, extent, s.swapchain.handle.swapchain, fresh)) {
        return false;
    }
    destroySwapchain(s, s.swapchain);
    s.swapchain = std::move(fresh);
    return true;
}

VkExtent2D framebufferExtent(GLFWwindow* window) {
    int width  = 0;
    int height = 0;
    glfwGetFramebufferSize(window, &width, &height);
    return { static_cast<uint32_t>(width), static_cast<uint32_t>(height) };
}

bool sameExtent(VkExtent2D a, VkExtent2D b) {
    return a.width == b.width && a.height == b.height;
}

void createDevice(State& s, GLFWwindow* window) {
    s.window = window;
#ifdef VULKAN_LAYER_PATH
    // The validation layer comes from the vcpkg package, so point the loader
    // at it.
#ifdef _WIN32
    _putenv_s("VK_ADD_LAYER_PATH", VULKAN_LAYER_PATH);
#else
    setenv("VK_ADD_LAYER_PATH", VULKAN_LAYER_PATH, 1);
#endif
#endif
    vkb::InstanceBuilder instanceBuilder(vkGetInstanceProcAddr);
    instanceBuilder.set_app_name("maze")
        .require_api_version(apiVersion)
        .use_default_debug_messenger()
        .set_debug_callback(debugCallback);
#ifndef NDEBUG
    // A missing layer fails the build of the instance, so a run with no layer
    // cannot report zero validation messages.
    instanceBuilder.enable_validation_layers(true)
        .add_validation_feature_enable(
            VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT)
        .add_validation_feature_enable(
            VK_VALIDATION_FEATURE_ENABLE_BEST_PRACTICES_EXT);
#endif
    uint32_t     extensionCount = 0;
    const char** extensions =
        glfwGetRequiredInstanceExtensions(&extensionCount);
    for (uint32_t i = 0; i < extensionCount; i++) {
        instanceBuilder.enable_extension(extensions[i]);
    }
    auto instanceResult = instanceBuilder.build();
    if (!instanceResult) {
        fail("instance", instanceResult.error().message());
    }
    s.instance = instanceResult.value();

    if (glfwCreateWindowSurface(s.instance.instance, window, nullptr,
                                &s.surface) != VK_SUCCESS) {
        fail("surface", "glfwCreateWindowSurface failed");
    }

    // The features the shaders and the passes need. Each was found by a
    // validation message.
    VkPhysicalDeviceDynamicRenderingFeaturesKHR renderingFeatures{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR
    };
    renderingFeatures.dynamicRendering = VK_TRUE;
    VkPhysicalDeviceSynchronization2FeaturesKHR syncFeatures{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR
    };
    syncFeatures.synchronization2 = VK_TRUE;
    // Slang turns discard into DemoteToHelperInvocation.
    VkPhysicalDeviceShaderDemoteToHelperInvocationFeaturesEXT demoteFeatures{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DEMOTE_TO_HELPER_INVOCATION_FEATURES_EXT
    };
    demoteFeatures.shaderDemoteToHelperInvocation = VK_TRUE;
    // Slang computes SV_InstanceID as InstanceIndex - BaseInstance.
    VkPhysicalDeviceVulkan11Features features11{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES
    };
    features11.shaderDrawParameters = VK_TRUE;
    // Occlusion queries reset one query at a time, on the host.
    VkPhysicalDeviceVulkan12Features features12{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES
    };
    features12.hostQueryReset = VK_TRUE;
    VkPhysicalDeviceFeatures features10{};
    // Text blends with the second fragment output.
    features10.dualSrcBlend = VK_TRUE;
    // The depth prepass masks one attachment and not the other.
    features10.independentBlend = VK_TRUE;
    // pbr samples the point shadow maps as a cube map array.
    features10.imageCubeArray = VK_TRUE;

    auto physicalResult =
        vkb::PhysicalDeviceSelector(s.instance)
            .set_surface(s.surface)
            .set_required_features(features10)
            .set_minimum_version(VK_API_VERSION_MAJOR(apiVersion),
                                 VK_API_VERSION_MINOR(apiVersion))
            .set_required_features_11(features11)
            .set_required_features_12(features12)
            .add_required_extension(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME)
            .add_required_extension(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME)
            .add_required_extension_features(renderingFeatures)
            .add_required_extension(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME)
            .add_required_extension_features(syncFeatures)
            .add_required_extension(
                VK_EXT_SHADER_DEMOTE_TO_HELPER_INVOCATION_EXTENSION_NAME)
            .add_required_extension_features(demoteFeatures)
            .select();
    if (!physicalResult) {
        fail("physical device", physicalResult.error().message());
    }
    SPONGE_GPU_INFO("GPU: {}", physicalResult->properties.deviceName);

    auto deviceResult = vkb::DeviceBuilder(physicalResult.value()).build();
    if (!deviceResult) {
        fail("device", deviceResult.error().message());
    }
    s.device   = deviceResult.value();
    s.dispatch = s.device.make_table();

    auto queueResult = s.device.get_queue(vkb::QueueType::graphics);
    auto queueFamily = s.device.get_queue_index(vkb::QueueType::graphics);
    if (!queueResult || !queueFamily) {
        fail("queue", "no graphics queue");
    }
    s.queue       = queueResult.value();
    s.queueFamily = queueFamily.value();

    VmaVulkanFunctions functions{};
    functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    functions.vkGetDeviceProcAddr   = vkGetDeviceProcAddr;
    VmaAllocatorCreateInfo allocatorInfo{};
    allocatorInfo.instance         = s.instance.instance;
    allocatorInfo.physicalDevice   = s.device.physical_device.physical_device;
    allocatorInfo.device           = s.device.device;
    allocatorInfo.vulkanApiVersion = apiVersion;
    allocatorInfo.pVulkanFunctions = &functions;
    vmaCreateAllocator(&allocatorInfo, &s.allocator);

    for (FrameSlot& frame : s.frames) {
        VkCommandPoolCreateInfo poolInfo{
            VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO
        };
        poolInfo.flags            = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        poolInfo.queueFamilyIndex = s.queueFamily;
        vkCreateCommandPool(s.device.device, &poolInfo, nullptr, &frame.pool);

        VkCommandBufferAllocateInfo allocate{
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO
        };
        allocate.commandPool        = frame.pool;
        allocate.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1;
        vkAllocateCommandBuffers(s.device.device, &allocate,
                                 &frame.commandBuffer);

        // Signaled, so the first wait on the slot returns at once.
        VkFenceCreateInfo fenceInfo{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        vkCreateFence(s.device.device, &fenceInfo, nullptr, &frame.fence);

        VkSemaphoreCreateInfo semaphoreInfo{
            VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO
        };
        vkCreateSemaphore(s.device.device, &semaphoreInfo, nullptr,
                          &frame.acquired);
    }

#ifdef ENABLE_CAPTURE
    // Only the capture report reads the frame stamps, so a build without it
    // has no pool and writes none. A queue family with no valid timestamp bits
    // gives none either.
    uint32_t familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(
        s.device.physical_device.physical_device, &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(
        s.device.physical_device.physical_device, &familyCount,
        families.data());
    if (families[s.queueFamily].timestampValidBits > 0) {
        VkQueryPoolCreateInfo stampsInfo{
            VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO
        };
        stampsInfo.queryType  = VK_QUERY_TYPE_TIMESTAMP;
        stampsInfo.queryCount = framesInFlight * stampsPerFrame;
        vkCreateQueryPool(s.device.device, &stampsInfo, nullptr,
                          &s.frameStamps);
    }
#endif

    if (!createSwapchain(s, framebufferExtent(window), VK_NULL_HANDLE,
                         s.swapchain)) {
        fail("swapchain", "could not be created");
    }
    s.ready = true;
}

void destroyDevice(State& s) {
    if (!s.ready) {
        return;
    }
    vkDeviceWaitIdle(s.device.device);

    destroyAllPipelines();
    destroyAllStages();
    destroyAllImages();
    destroyAllQueryPools();
    destroyAllResources();

    // Anything left is an allocation no table owned, so nothing freed it.
    VmaTotalStatistics statistics{};
    vmaCalculateStatistics(s.allocator, &statistics);
    SPONGE_GPU_INFO("Vulkan allocations left after teardown: {}",
                    statistics.total.statistics.allocationCount);

    destroySwapchain(s, s.swapchain);
    for (FrameSlot& frame : s.frames) {
        vkDestroySemaphore(s.device.device, frame.acquired, nullptr);
        vkDestroyFence(s.device.device, frame.fence, nullptr);
        vkDestroyCommandPool(s.device.device, frame.pool, nullptr);
    }
    vkDestroyQueryPool(s.device.device, s.frameStamps, nullptr);
    s.frameStamps = VK_NULL_HANDLE;
    vmaDestroyAllocator(s.allocator);
    vkb::destroy_device(s.device);
    vkb::destroy_surface(s.instance, s.surface);
    vkb::destroy_instance(s.instance);
    s.ready = false;
    fmt::print(stderr, "Vulkan validation messages: {}\n", messageCount.load());
}

}  // namespace

State& state() {
    return vulkanState;
}

uint32_t validationMessages() {
    return messageCount.load();
}

VkCommandBuffer frameCommands() {
    auto&      s     = state();
    FrameSlot& frame = s.frames[s.frameNumber % framesInFlight];
    if (s.recording) {
        return frame.commandBuffer;
    }
    {
        const WaitTimer timer(s.waits.fence);
        vkWaitForFences(s.device.device, 1, &frame.fence, VK_TRUE,
                        fenceTimeout);
    }
    vkResetCommandPool(s.device.device, frame.pool, 0);

    VkCommandBufferBeginInfo begin{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO
    };
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(frame.commandBuffer, &begin);
    restartFrameStamps(s, static_cast<uint32_t>(s.frameNumber % framesInFlight),
                       frame.commandBuffer);
    s.recording          = true;
    s.backbufferAcquired = false;
    s.backbufferWritten  = false;
    s.acquireWaited      = false;
    resetUniformMemory(s.frameNumber % framesInFlight);
    resetDynamicMemory(s.frameNumber % framesInFlight);
    return frame.commandBuffer;
}

namespace {

bool acquireBackbuffer(State& s) {
    if (s.backbufferAcquired) {
        return true;
    }
    const VkExtent2D extent = framebufferExtent(s.window);
    // A minimised window has no size to draw to.
    if (extent.width == 0 || extent.height == 0) {
        return false;
    }
    // Windows does not always report an out of date swapchain on a resize, so
    // the size is compared as well.
    if ((s.swapchainStale || !sameExtent(extent, s.swapchain.handle.extent)) &&
        !recreateSwapchain(s, extent)) {
        return false;
    }
    s.swapchainStale = false;

    VkCommandBuffer commands = frameCommands();
    FrameSlot&      frame    = s.frames[s.frameNumber % framesInFlight];
    VkResult        acquire  = VK_SUCCESS;
    {
        const WaitTimer timer(s.waits.acquire);
        acquire = vkAcquireNextImageKHR(
            s.device.device, s.swapchain.handle.swapchain, fenceTimeout,
            frame.acquired, VK_NULL_HANDLE, &s.imageIndex);
    }
    if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
        recreateSwapchain(s, extent);
        return false;
    }
    if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR) {
        SPONGE_GPU_ERROR("Acquire failed: {}", static_cast<int>(acquire));
        return false;
    }

    cmdBarrier(commands,
               imageBarrier(s.swapchain.images[s.imageIndex],
                            VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0,
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT));
    s.backbufferAcquired = true;
    return true;
}

}  // namespace

bool beginBackbufferRendering(const std::array<float, 4>* clear) {
    auto& s = state();
    if (!acquireBackbuffer(s)) {
        return false;
    }
    // The image has no content until a pass writes it, so the first pass
    // clears whatever it asks for.
    const std::array<float, 4>& value =
        clear != nullptr ? *clear : s.clearColor;
    VkRenderingAttachmentInfo color{
        VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
    };
    color.imageView        = s.swapchain.views[s.imageIndex];
    color.imageLayout      = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp           = clear != nullptr || !s.backbufferWritten ?
                                 VK_ATTACHMENT_LOAD_OP_CLEAR :
                                 VK_ATTACHMENT_LOAD_OP_LOAD;
    color.storeOp          = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color = { { value[0], value[1], value[2], value[3] } };

    VkRenderingInfo rendering{ VK_STRUCTURE_TYPE_RENDERING_INFO };
    rendering.renderArea           = { { 0, 0 }, s.swapchain.handle.extent };
    rendering.layerCount           = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments    = &color;
    VkCommandBuffer commands       = frameCommands();
    s.dispatch.cmdBeginRenderingKHR(commands, &rendering);

    s.backbufferWritten = true;
    s.pass = { commands, PassFlip::Flipped, s.swapchain.handle.extent, 0 };
    s.pass.colors[0]  = s.swapchain.handle.image_format;
    s.pass.colorCount = 1;
    return true;
}

void endRendering() {
    auto& s = state();
    if (s.pass.commands == VK_NULL_HANDLE) {
        return;
    }
    s.dispatch.cmdEndRenderingKHR(s.pass.commands);
    const uint32_t framebuffer = s.pass.framebuffer;
    s.pass                     = {};
    finishOffscreen(framebuffer);
}

void flushFrame() {
    auto& s = state();
    if (!s.recording) {
        return;
    }
    FrameSlot& frame = s.frames[s.frameNumber % framesInFlight];
    vkEndCommandBuffer(frame.commandBuffer);

    VkSemaphoreSubmitInfo wait{ VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
    wait.semaphore = frame.acquired;
    wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkCommandBufferSubmitInfo commands{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO
    };
    commands.commandBuffer = frame.commandBuffer;
    // The image is waited for once. Without an image there is nothing to wait
    // for.
    const bool    waits = s.backbufferAcquired && !s.acquireWaited;
    VkSubmitInfo2 submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO_2 };
    submit.waitSemaphoreInfoCount = waits ? 1U : 0U;
    submit.pWaitSemaphoreInfos    = &wait;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos    = &commands;

    VkFenceCreateInfo fenceInfo{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkFence           fence = VK_NULL_HANDLE;
    vkCreateFence(s.device.device, &fenceInfo, nullptr, &fence);
    {
        const std::scoped_lock lock(s.queueMutex);
        s.dispatch.queueSubmit2KHR(s.queue, 1, &submit, fence);
    }
    vkWaitForFences(s.device.device, 1, &fence, VK_TRUE, fenceTimeout);
    vkDestroyFence(s.device.device, fence, nullptr);
    s.acquireWaited = s.acquireWaited || waits;

    vkResetCommandPool(s.device.device, frame.pool, 0);
    VkCommandBufferBeginInfo begin{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO
    };
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(frame.commandBuffer, &begin);
}

// Closes the frame: a frame with no pass on the backbuffer clears it, then
// the commands go to the queue and the image to the screen.
void endFrame() {
    auto& s = state();
    if (!s.ready) {
        return;
    }
    endRendering();
    if (!s.backbufferAcquired) {
        if (!beginBackbufferRendering(nullptr)) {
            s.recording = false;
            return;
        }
        endRendering();
    }

    FrameSlot& frame = s.frames[s.frameNumber % framesInFlight];
    cmdBarrier(frame.commandBuffer,
               imageBarrier(s.swapchain.images[s.imageIndex],
                            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, 0));
    if (s.frameStamps != VK_NULL_HANDLE) {
        const auto slot = static_cast<uint32_t>(s.frameNumber % framesInFlight);
        writeFrameStamp(s, frame.commandBuffer, slot * stampsPerFrame + 1);
        s.frameStamped[slot] = true;
    }
    vkEndCommandBuffer(frame.commandBuffer);
    vkResetFences(s.device.device, 1, &frame.fence);

    VkSemaphoreSubmitInfo wait{ VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
    wait.semaphore = frame.acquired;
    wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSemaphoreSubmitInfo signal{ VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
    signal.semaphore = s.swapchain.presentable[s.imageIndex];
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo commands{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO
    };
    commands.commandBuffer = frame.commandBuffer;
    VkSubmitInfo2 submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO_2 };
    submit.waitSemaphoreInfoCount   = s.acquireWaited ? 0U : 1U;
    submit.pWaitSemaphoreInfos      = &wait;
    submit.commandBufferInfoCount   = 1;
    submit.pCommandBufferInfos      = &commands;
    submit.signalSemaphoreInfoCount = 1;
    submit.pSignalSemaphoreInfos    = &signal;
    const WaitTimer presentTimer(s.waits.present);
    {
        const std::scoped_lock lock(s.queueMutex);
        s.dispatch.queueSubmit2KHR(s.queue, 1, &submit, frame.fence);
    }

    VkPresentInfoKHR present{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores    = &s.swapchain.presentable[s.imageIndex];
    present.swapchainCount     = 1;
    present.pSwapchains        = &s.swapchain.handle.swapchain;
    present.pImageIndices      = &s.imageIndex;
    VkResult presented         = VK_SUCCESS;
    {
        const std::scoped_lock lock(s.queueMutex);
        presented = vkQueuePresentKHR(s.queue, &present);
    }
    if (presented == VK_ERROR_OUT_OF_DATE_KHR ||
        presented == VK_SUBOPTIMAL_KHR) {
        recreateSwapchain(s, framebufferExtent(s.window));
    }
    s.recording          = false;
    s.backbufferAcquired = false;
    s.backbufferWritten  = false;
    s.frameNumber++;
}

}  // namespace sponge::gpu::vulkan

namespace sponge::gpu {

Context::Context() {
    // GLFW makes no context. The surface comes from Vulkan.
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);

    // dpi scaling
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, 1);

    // Hidden until the application has finished onUserCreate().
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
}

Context::~Context() {
    vulkan::destroyDevice(vulkan::state());
}

void Context::init(GLFWwindow* window) const {
    SPONGE_GPU_INFO("Initializing Vulkan");
    vulkan::createDevice(vulkan::state(), window);
}

// Vulkan has no current context, so any thread can record and submit.
// A present mode that is not supported falls back to FIFO, which every device
// has. The change takes effect at the next frame.
void Context::setVerticalSync(const VerticalSync mode) const {
    auto& s          = vulkan::state();
    s.presentMode    = mode == VerticalSync::On ? VK_PRESENT_MODE_FIFO_KHR :
                                                  VK_PRESENT_MODE_IMMEDIATE_KHR;
    s.swapchainStale = true;
}

void Context::flip(void*) const {
    vulkan::endFrame();
}

Context::WaitTimes Context::takeWaitTimes() const {
    using std::chrono::duration_cast;
    using std::chrono::microseconds;

    auto&      waits = vulkan::state().waits;
    const auto us    = [](const std::chrono::nanoseconds ns) {
        return static_cast<uint32_t>(duration_cast<microseconds>(ns).count());
    };
    const WaitTimes taken{ us(waits.fence), us(waits.acquire),
                           us(waits.present) };
    waits = {};
    return taken;
}

Context::GpuFrameTimes Context::gpuFrameTimes() const {
    const auto& frame = vulkan::state().gpuFrame;
    return { frame.spanMs, frame.idleMs };
}

}  // namespace sponge::gpu
