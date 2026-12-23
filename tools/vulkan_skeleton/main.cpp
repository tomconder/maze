// Vulkan skeleton for the migration plan, Phase 0. It clears the swapchain
// image each frame and lets the validation layer, with synchronization
// validation and Best Practices on, check every call. It does not share code
// with the GL renderer. The swapchain is rebuilt when the window size changes
// or the driver reports it out of date. Stopgap: a rebuild waits for the
// device to go idle.
//
// Usage: vulkan_skeleton [--frames=N] [--shaders=PATH] [--check-uploads]
//                        [--check-pipeline] [--pipeline-cache=PATH]
//                        [--resize-every=K] [--check-formats]
//                        [--check-shadows] [--describe=PREFIX]
// With --describe the program logs the inputs and bindings of every stage whose
// name starts with PREFIX.
// With --check-formats the program checks the formats the GL renderer uses
// against the device, draws into the HDR targets and samples BC5 and BC7.
// With --resize-every the program changes the window size every K frames,
// minimizes it once, and fails if a size change does not rebuild the
// swapchain.
// With --pipeline-cache the pipeline cache starts from the file at PATH, if it
// exists, and is saved there at exit.
// With --check-pipeline (needs --shaders) the program draws the quad shaders
// offscreen with a pipeline built from reflection and checks the pixels.
// With --check-uploads the program uploads a buffer and an image through VMA
// and a staging buffer, reads them back and compares them. A difference or a
// leaked allocation makes the exit code non-zero.
// With --shaders the program loads the SPIR-V from the shader pack at PATH,
// reflects every stage and creates its shader module and descriptor set layout
// before the first frame.
// With --frames the program exits after N frames. The exit code is the number
// of validation errors and warnings, capped at 255.

#include "drawscene.hpp"
#include "formatcheck.hpp"
#include "framecheck.hpp"
#include "gpumemory.hpp"
#include "imguicheck.hpp"
#include "imguilayer.hpp"
#include "pipelinecache.hpp"
#include "pipelinecheck.hpp"
#include "pointshadowcheck.hpp"
#include "prepasscheck.hpp"
#include "querycheck.hpp"
#include "samples.hpp"
#include "shadermodules.hpp"
#include "shadowcheck.hpp"
#include "taacheck.hpp"
#include "uploadcheck.hpp"
#include <imgui.h>

#include <vulkan/vulkan.h>

#include <GLFW/glfw3.h>
#include <spdlog/spdlog.h>
#include <VkBootstrap.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr uint32_t windowWidth           = 1280;
constexpr uint32_t windowHeight          = 720;
constexpr uint32_t framesInFlight        = 2;
constexpr uint32_t timestampsPerFrame    = 2;
constexpr uint32_t timestampWords        = 2;  // the value and its availability
constexpr uint32_t maxExitCode           = 255;
constexpr uint64_t fenceTimeout          = UINT64_MAX;
constexpr std::string_view framesFlag    = "--frames=";
constexpr std::string_view shadersFlag   = "--shaders=";
constexpr std::string_view uploadFlag    = "--check-uploads";
constexpr std::string_view pipelineFlag  = "--check-pipeline";
constexpr std::string_view formatsFlag   = "--check-formats";
constexpr std::string_view describeFlag  = "--describe=";
constexpr std::string_view shadowsFlag   = "--check-shadows";
constexpr std::string_view prepassFlag   = "--check-prepass";
constexpr std::string_view taaFlag       = "--check-taa";
constexpr std::string_view ringFlag      = "--check-frames";
constexpr std::string_view queriesFlag   = "--check-queries";
constexpr std::string_view imguiCheckArg = "--check-imgui";
constexpr std::string_view imguiArg      = "--imgui";
constexpr std::string_view cacheFlag     = "--pipeline-cache=";
constexpr std::string_view resizeFlag    = "--resize-every=";
constexpr uint32_t         minimizeStep  = 5;
constexpr double           minimizedWait = 0.05;

std::atomic<uint32_t> validationMessages{ 0 };

VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT      severity,
    VkDebugUtilsMessageTypeFlagsEXT             type,
    const VkDebugUtilsMessengerCallbackDataEXT* data, void* /*user*/) {
    // General messages come from the loader and other vendors' layers, so they
    // are logged but do not count against the gate.
    constexpr VkDebugUtilsMessageTypeFlagsEXT counted =
        VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
        VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    const uint32_t increment = (type & counted) != 0 ? 1 : 0;
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        spdlog::error("[{}] {}",
                      data->pMessageIdName ? data->pMessageIdName : "",
                      data->pMessage);
        validationMessages += increment;
        return VK_FALSE;
    }
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        spdlog::warn("[{}] {}",
                     data->pMessageIdName ? data->pMessageIdName : "",
                     data->pMessage);
        validationMessages += increment;
    }
    return VK_FALSE;
}

struct Frame {
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    VkFence         fence         = VK_NULL_HANDLE;
    VkSemaphore     acquired      = VK_NULL_HANDLE;
};

VkImageMemoryBarrier2 imageBarrier(VkImage image, VkImageLayout oldLayout,
                                   VkImageLayout         newLayout,
                                   VkPipelineStageFlags2 srcStage,
                                   VkAccessFlags2        srcAccess,
                                   VkPipelineStageFlags2 dstStage,
                                   VkAccessFlags2        dstAccess) {
    VkImageMemoryBarrier2 barrier{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
    barrier.srcStageMask        = srcStage;
    barrier.srcAccessMask       = srcAccess;
    barrier.dstStageMask        = dstStage;
    barrier.dstAccessMask       = dstAccess;
    barrier.oldLayout           = oldLayout;
    barrier.newLayout           = newLayout;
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
    vkCmdPipelineBarrier2(commandBuffer, &dependency);
}

void recordFrame(VkCommandBuffer commandBuffer, VkImage image, VkImageView view,
                 VkExtent2D extent, uint64_t frameNumber,
                 const skeleton::DrawScene* scene, VkQueryPool timestamps,
                 uint32_t firstQuery, skeleton::ImGuiLayer* gui) {
    VkCommandBufferBeginInfo begin{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO
    };
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commandBuffer, &begin);

    // The GPU time of the frame: the slot's two timestamps.
    vkCmdResetQueryPool(commandBuffer, timestamps, firstQuery,
                        timestampsPerFrame);
    vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         timestamps, firstQuery);

    cmdBarrier(commandBuffer,
               imageBarrier(image, VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT));

    const float pulse =
        0.5F + 0.5F * static_cast<float>(frameNumber % 120) / 120.F;
    VkRenderingAttachmentInfo color{
        VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
    };
    color.imageView        = view;
    color.imageLayout      = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp           = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp          = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color = { { 0.1F, 0.2F * pulse, 0.4F * pulse, 1.F } };

    VkRenderingInfo rendering{ VK_STRUCTURE_TYPE_RENDERING_INFO };
    rendering.renderArea           = { { 0, 0 }, extent };
    rendering.layerCount           = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments    = &color;
    vkCmdBeginRendering(commandBuffer, &rendering);
    if (scene != nullptr) {
        scene->record(commandBuffer, extent,
                      static_cast<uint32_t>(frameNumber % framesInFlight));
    }
    if (gui != nullptr) {
        gui->record(commandBuffer);
    }
    vkCmdEndRendering(commandBuffer);

    cmdBarrier(commandBuffer,
               imageBarrier(image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_NONE, 0));

    vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         timestamps, firstQuery + 1);
    vkEndCommandBuffer(commandBuffer);
}

bool hasFlag(int argc, char** argv, std::string_view flag) {
    for (int i = 1; i < argc; i++) {
        if (std::string_view(argv[i]) == flag) {
            return true;
        }
    }
    return false;
}

struct Swapchain {
    vkb::Swapchain           handle;
    std::vector<VkImage>     images;
    std::vector<VkImageView> views;
    // One present semaphore per swapchain image: the presentation engine can
    // still hold the semaphore of an image when the next frame in flight
    // starts.
    std::vector<VkSemaphore> presentable;
};

bool createSwapchain(vkb::Device& device, VkExtent2D extent, VkSwapchainKHR old,
                     Swapchain& out) {
    auto result =
        vkb::SwapchainBuilder(device)
            .use_default_format_selection()
            .set_desired_present_mode(VK_PRESENT_MODE_FIFO_KHR)
            .set_desired_extent(extent.width, extent.height)
            .set_old_swapchain(old)
            .add_image_usage_flags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)
            .build();
    if (!result) {
        spdlog::error("Swapchain: {}", result.error().message());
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
        vkCreateSemaphore(device.device, &semaphoreInfo, nullptr, &semaphore);
    }
    return true;
}

void destroySwapchain(vkb::Device& device, Swapchain& swapchain) {
    for (VkSemaphore semaphore : swapchain.presentable) {
        vkDestroySemaphore(device.device, semaphore, nullptr);
    }
    swapchain.handle.destroy_image_views(swapchain.views);
    vkb::destroy_swapchain(swapchain.handle);
    swapchain = {};
}

// Waits for the device to be idle, then replaces the swapchain. The old one is
// kept if the new one cannot be built.
bool recreateSwapchain(vkb::Device& device, VkExtent2D extent,
                       Swapchain& swapchain) {
    vkDeviceWaitIdle(device.device);
    Swapchain fresh;
    if (!createSwapchain(device, extent, swapchain.handle.swapchain, fresh)) {
        return false;
    }
    destroySwapchain(device, swapchain);
    swapchain = std::move(fresh);
    return true;
}

VkExtent2D framebufferExtent(GLFWwindow* window) {
    int width  = 0;
    int height = 0;
    glfwGetFramebufferSize(window, &width, &height);
    return { static_cast<uint32_t>(width), static_cast<uint32_t>(height) };
}

bool operator==(VkExtent2D a, VkExtent2D b) {
    return a.width == b.width && a.height == b.height;
}

std::filesystem::path parsePath(int argc, char** argv, std::string_view flag) {
    for (int i = 1; i < argc; i++) {
        const std::string_view arg = argv[i];
        if (arg.starts_with(flag)) {
            return arg.substr(flag.size());
        }
    }
    return {};
}

uint64_t parseCount(int argc, char** argv, std::string_view flag) {
    for (int i = 1; i < argc; i++) {
        const std::string_view arg = argv[i];
        if (arg.starts_with(flag)) {
            return std::strtoull(arg.data() + flag.size(), nullptr, 10);
        }
    }
    return 0;
}

struct Options {
    uint64_t              frames = 0;
    std::filesystem::path shaderPack;
    std::filesystem::path cachePath;
    std::string           describe;
    bool                  checkUploads  = false;
    bool                  checkPipeline = false;
    bool                  checkFormats  = false;
    bool                  checkShadows  = false;
    bool                  checkPrepass  = false;
    bool                  checkTaa      = false;
    bool                  checkFrames   = false;
    bool                  checkQueries  = false;
    bool                  checkImGui    = false;
    bool                  imgui         = false;
    uint64_t              resizeEvery   = 0;
};

int run(const Options& options) {
    const uint64_t               maxFrames         = options.frames;
    const std::filesystem::path& shaderPack        = options.shaderPack;
    const std::filesystem::path& cachePath         = options.cachePath;
    const bool                   checkUploadsFlag  = options.checkUploads;
    const bool                   checkPipelineFlag = options.checkPipeline;
    const bool                   checkFormatsFlag  = options.checkFormats;
    const bool                   checkShadowsFlag  = options.checkShadows;
    const bool                   checkPrepassFlag  = options.checkPrepass;
    const bool                   checkTaaFlag      = options.checkTaa;
    const bool                   checkFramesFlag   = options.checkFrames;
    const bool                   checkQueriesFlag  = options.checkQueries;
    const bool                   checkImGuiFlag    = options.checkImGui;
    const bool                   imguiFlag         = options.imgui;
    const uint64_t               resizeEvery       = options.resizeEvery;
    if (glfwInit() == GLFW_FALSE) {
        spdlog::error("glfwInit failed");
        return 1;
    }
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    GLFWwindow* window = glfwCreateWindow(static_cast<int>(windowWidth),
                                          static_cast<int>(windowHeight),
                                          "vulkan skeleton", nullptr, nullptr);
    if (window == nullptr) {
        spdlog::error("glfwCreateWindow failed");
        return 1;
    }

    vkb::InstanceBuilder instanceBuilder(vkGetInstanceProcAddr);
    instanceBuilder.set_app_name("vulkan_skeleton")
        .require_api_version(1, 3, 0)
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
        spdlog::error("Instance: {}", instanceResult.error().message());
        return 1;
    }
    vkb::Instance instance = instanceResult.value();

    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (glfwCreateWindowSurface(instance.instance, window, nullptr, &surface) !=
        VK_SUCCESS) {
        spdlog::error("glfwCreateWindowSurface failed");
        return 1;
    }

    VkPhysicalDeviceVulkan13Features features13{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES
    };
    features13.dynamicRendering = VK_TRUE;
    features13.synchronization2 = VK_TRUE;
    // Slang turns discard into DemoteToHelperInvocation.
    features13.shaderDemoteToHelperInvocation = VK_TRUE;
    // Slang computes SV_InstanceID as InstanceIndex - BaseInstance.
    VkPhysicalDeviceVulkan11Features features11{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES
    };
    features11.shaderDrawParameters = VK_TRUE;
    // Text blends with the second fragment output.
    VkPhysicalDeviceFeatures features10{};
    features10.dualSrcBlend = VK_TRUE;
    // pbr samples the point shadow maps as a cube map array.
    features10.imageCubeArray = VK_TRUE;
    auto physicalResult       = vkb::PhysicalDeviceSelector(instance)
                                    .set_surface(surface)
                                    .set_required_features(features10)
                                    .set_minimum_version(1, 3)
                                    .set_required_features_11(features11)
                                    .set_required_features_13(features13)
                                    .select();
    if (!physicalResult) {
        spdlog::error("Physical device: {}", physicalResult.error().message());
        return 1;
    }
    spdlog::info("GPU: {}", physicalResult->properties.deviceName);

    auto deviceResult = vkb::DeviceBuilder(physicalResult.value()).build();
    if (!deviceResult) {
        spdlog::error("Device: {}", deviceResult.error().message());
        return 1;
    }
    vkb::Device device = deviceResult.value();

    auto queueResult = device.get_queue(vkb::QueueType::graphics);
    auto queueFamily = device.get_queue_index(vkb::QueueType::graphics);
    if (!queueResult || !queueFamily) {
        spdlog::error("No graphics queue");
        return 1;
    }
    VkQueue queue = queueResult.value();

    VkExtent2D requested = framebufferExtent(window);
    Swapchain  swapchain;
    if (!createSwapchain(device, requested, VK_NULL_HANDLE, swapchain)) {
        return 1;
    }

    std::vector<skeleton::ShaderModule> shaders;
    if (!shaderPack.empty()) {
        const bool loaded =
            skeleton::loadShaderModules(device.device, shaderPack, shaders);
        spdlog::info("{} shader stages loaded", shaders.size());
        if (!loaded) {
            skeleton::destroyShaderModules(device.device, shaders);
            return 1;
        }
        skeleton::describeShaders(shaders, options.describe);
    }

    // The allocator must go before the device, so it is reset by hand below.
    int                                uploadStatus = 0;
    std::optional<skeleton::GpuMemory> memory;
    memory.emplace(instance.instance, physicalResult->physical_device,
                   device.device, queue, queueFamily.value());
    if (checkUploadsFlag && !skeleton::checkUploads(*memory)) {
        uploadStatus = 1;
    }
    std::optional<skeleton::PipelineCache> cache;
    cache.emplace(device.device, cachePath);
    if (checkPipelineFlag &&
        !skeleton::checkPipeline(device.device, *memory, shaders,
                                 cache->handle())) {
        uploadStatus = 1;
    }

    if (checkFormatsFlag &&
        !skeleton::checkFormats(physicalResult->physical_device, device.device,
                                *memory, shaders, cache->handle())) {
        uploadStatus = 1;
    }

    if (checkShadowsFlag &&
        !skeleton::checkPointShadows(device.device, *memory, shaders,
                                     cache->handle())) {
        uploadStatus = 1;
    }
    if (checkImGuiFlag &&
        !skeleton::checkImGui(instance.instance,
                              physicalResult->physical_device, device.device,
                              *memory, cache->handle())) {
        uploadStatus = 1;
    }
    if (checkQueriesFlag && !skeleton::checkQueries(device.device, *memory,
                                                    shaders, cache->handle())) {
        uploadStatus = 1;
    }
    if (checkFramesFlag && !skeleton::checkFrames(device.device, *memory,
                                                  shaders, cache->handle())) {
        uploadStatus = 1;
    }
    if (checkTaaFlag &&
        !skeleton::checkTaa(device.device, *memory, shaders, cache->handle())) {
        uploadStatus = 1;
    }
    if (checkPrepassFlag && !skeleton::checkPrepass(device.device, *memory,
                                                    shaders, cache->handle())) {
        uploadStatus = 1;
    }
    if (checkShadowsFlag && !skeleton::checkShadows(device.device, *memory,
                                                    shaders, cache->handle())) {
        uploadStatus = 1;
    }

    // With a shader pack, the swapchain pass draws the quad on top of the
    // clear.
    // The projection covers the swapchain extent, so a resize rebuilds it.
    // The quad changes colour every frame, so each frame in flight has its own
    // slice of the uniform block.
    uint64_t                           frameNumber = 0;
    std::optional<skeleton::DrawScene> scene;
    auto                               buildScene = [&]() {
        scene.reset();
        auto quad = skeleton::quadDraw(shaders, swapchain.handle.extent);
        if (!quad) {
            return;
        }
        quad->writeBlock = [inner = quad->writeBlock, &frameNumber](
                               const skeleton::ReflectedBinding& block,
                               std::byte*                        data) {
            constexpr uint64_t period = 120;
            const float        phase =
                static_cast<float>(frameNumber % period) / period;
            const std::array<float, 4> color = { 1.F - phase, phase, 0.5F,
                                                 1.F };
            return inner(block, data) &&
                   skeleton::setMember(block, data, "color", color.data(),
                                       sizeof(color));
        };
        scene.emplace(
            device.device, *memory, *quad, swapchain.handle.image_format,
            skeleton::RenderTarget::Swapchain, cache->handle(), framesInFlight);
        if (!scene->valid()) {
            uploadStatus = 1;
        }
    };
    buildScene();

    VkCommandPoolCreateInfo poolInfo{
        VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO
    };
    poolInfo.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = queueFamily.value();
    VkCommandPool pool        = VK_NULL_HANDLE;
    vkCreateCommandPool(device.device, &poolInfo, nullptr, &pool);

    VkSemaphoreCreateInfo semaphoreInfo{
        VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO
    };
    VkFenceCreateInfo fenceInfo{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

    std::array<Frame, framesInFlight> frames{};
    for (Frame& frame : frames) {
        VkCommandBufferAllocateInfo allocate{
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO
        };
        allocate.commandPool        = pool;
        allocate.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1;
        vkAllocateCommandBuffers(device.device, &allocate,
                                 &frame.commandBuffer);
        vkCreateFence(device.device, &fenceInfo, nullptr, &frame.fence);
        vkCreateSemaphore(device.device, &semaphoreInfo, nullptr,
                          &frame.acquired);
    }

    // GPU time per frame, from the timestamps of each slot. A slot is read
    // after its fence, when its frame has finished and before it is reused.
    VkQueryPoolCreateInfo timestampInfo{
        VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO
    };
    timestampInfo.queryType  = VK_QUERY_TYPE_TIMESTAMP;
    timestampInfo.queryCount = framesInFlight * timestampsPerFrame;
    VkQueryPool timestamps   = VK_NULL_HANDLE;
    vkCreateQueryPool(device.device, &timestampInfo, nullptr, &timestamps);
    // The ImGui overlay of the live loop, drawn after the scene.
    std::optional<skeleton::ImGuiLayer> gui;
    if (imguiFlag) {
        gui.emplace(window, instance.instance, physicalResult->physical_device,
                    device.device, queueFamily.value(), queue,
                    swapchain.handle.image_format,
                    static_cast<uint32_t>(swapchain.images.size()),
                    cache->handle());
    }
    double   gpuMilliseconds = 0.;
    uint64_t gpuSamples      = 0;

    uint32_t sizeChanges     = 0;
    uint32_t recreations     = 0;
    uint64_t nextResizeFrame = resizeEvery;
    uint32_t resizeStep      = 0;
    bool     resizePending   = false;
    bool     minimizedByUs   = false;
    while (glfwWindowShouldClose(window) == GLFW_FALSE &&
           (maxFrames == 0 || frameNumber < maxFrames)) {
        glfwPollEvents();

        // Test hook: change the window size every `resizeEvery` frames and
        // minimize it once.
        if (resizeEvery != 0 && frameNumber >= nextResizeFrame &&
            !minimizedByUs) {
            nextResizeFrame += resizeEvery;
            resizeStep++;
            if (resizeStep == minimizeStep) {
                glfwIconifyWindow(window);
                minimizedByUs = true;
            } else {
                const bool wide = sizeChanges % 2 == 1;
                glfwSetWindowSize(window, wide ? 1000 : 800, wide ? 500 : 600);
                sizeChanges++;
            }
            glfwPollEvents();
        }

        const VkExtent2D current = framebufferExtent(window);
        if (current.width == 0 || current.height == 0) {
            // Minimized: there is nothing to draw into.
            if (minimizedByUs) {
                glfwRestoreWindow(window);
                minimizedByUs = false;
            }
            glfwWaitEventsTimeout(minimizedWait);
            continue;
        }
        if (resizePending || !(current == requested)) {
            requested = current;
            if (!recreateSwapchain(device, requested, swapchain)) {
                uploadStatus = 1;
                break;
            }
            buildScene();
            resizePending = false;
            recreations++;
        }

        Frame& frame = frames[frameNumber % framesInFlight];

        vkWaitForFences(device.device, 1, &frame.fence, VK_TRUE, fenceTimeout);

        const auto slot = static_cast<uint32_t>(frameNumber % framesInFlight);
        const uint32_t firstQuery = slot * timestampsPerFrame;
        std::array<uint64_t, timestampsPerFrame * timestampWords> stamps{};
        // A slot has no timestamps before its first frame.
        const VkResult read =
            frameNumber < framesInFlight ?
                VK_NOT_READY :
                vkGetQueryPoolResults(
                    device.device, timestamps, firstQuery, timestampsPerFrame,
                    sizeof(stamps), stamps.data(),
                    timestampWords * sizeof(uint64_t),
                    VK_QUERY_RESULT_64_BIT |
                        VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if (read == VK_SUCCESS && stamps[1] != 0 && stamps[3] != 0) {
            gpuMilliseconds +=
                static_cast<double>(stamps[2] - stamps[0]) *
                physicalResult->properties.limits.timestampPeriod / 1e6;
            gpuSamples++;
        }

        uint32_t       imageIndex = 0;
        const VkResult acquire    = vkAcquireNextImageKHR(
            device.device, swapchain.handle.swapchain, fenceTimeout,
            frame.acquired, VK_NULL_HANDLE, &imageIndex);
        if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
            resizePending = true;
            continue;
        }
        if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR) {
            spdlog::error("Acquire failed: {}", static_cast<int>(acquire));
            break;
        }
        vkResetFences(device.device, 1, &frame.fence);

        if (scene && scene->valid()) {
            scene->update(static_cast<uint32_t>(frameNumber % framesInFlight));
        }

        if (gui) {
            gui->newFrame(swapchain.handle.extent);
            ImGui::Begin("Vulkan skeleton");
            ImGui::Text("Frame %s", std::to_string(frameNumber).c_str());
            ImGui::Text("GPU %.4f ms",
                        gpuSamples > 0 ?
                            gpuMilliseconds / static_cast<double>(gpuSamples) :
                            0.);
            ImGui::End();
        }

        vkResetCommandBuffer(frame.commandBuffer, 0);
        recordFrame(frame.commandBuffer, swapchain.images[imageIndex],
                    swapchain.views[imageIndex], swapchain.handle.extent,
                    frameNumber, scene && scene->valid() ? &*scene : nullptr,
                    timestamps, firstQuery, gui ? &*gui : nullptr);

        VkSemaphoreSubmitInfo wait{ VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
        wait.semaphore = frame.acquired;
        wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSemaphoreSubmitInfo signal{ VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
        signal.semaphore = swapchain.presentable[imageIndex];
        signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        VkCommandBufferSubmitInfo commands{
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO
        };
        commands.commandBuffer = frame.commandBuffer;

        VkSubmitInfo2 submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO_2 };
        submit.waitSemaphoreInfoCount   = 1;
        submit.pWaitSemaphoreInfos      = &wait;
        submit.commandBufferInfoCount   = 1;
        submit.pCommandBufferInfos      = &commands;
        submit.signalSemaphoreInfoCount = 1;
        submit.pSignalSemaphoreInfos    = &signal;
        vkQueueSubmit2(queue, 1, &submit, frame.fence);

        VkPresentInfoKHR present{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores    = &swapchain.presentable[imageIndex];
        present.swapchainCount     = 1;
        present.pSwapchains        = &swapchain.handle.swapchain;
        present.pImageIndices      = &imageIndex;
        const VkResult presented   = vkQueuePresentKHR(queue, &present);
        if (presented == VK_ERROR_OUT_OF_DATE_KHR ||
            presented == VK_SUBOPTIMAL_KHR || acquire == VK_SUBOPTIMAL_KHR) {
            resizePending = true;
        }

        frameNumber++;
    }

    vkDeviceWaitIdle(device.device);

    for (Frame& frame : frames) {
        vkDestroySemaphore(device.device, frame.acquired, nullptr);
        vkDestroyFence(device.device, frame.fence, nullptr);
    }
    gui.reset();
    vkDestroyCommandPool(device.device, pool, nullptr);
    vkDestroyQueryPool(device.device, timestamps, nullptr);
    scene.reset();
    cache.reset();
    if (memory->liveAllocations() != 0) {
        spdlog::error("{} allocations live at exit", memory->liveAllocations());
        uploadStatus = 1;
    }
    memory.reset();
    skeleton::destroyShaderModules(device.device, shaders);
    destroySwapchain(device, swapchain);
    vkb::destroy_device(device);
    vkb::destroy_surface(instance, surface);
    vkb::destroy_instance(instance);
    glfwDestroyWindow(window);
    glfwTerminate();

    if (resizeEvery != 0) {
        spdlog::info("{} size changes, {} swapchain rebuilds", sizeChanges,
                     recreations);
        if (recreations < sizeChanges) {
            spdlog::error("A size change did not rebuild the swapchain");
            uploadStatus = 1;
        }
    }
    if (gpuSamples > 0) {
        spdlog::info("GPU frame time {:.4f} ms over {} frames",
                     gpuMilliseconds / static_cast<double>(gpuSamples),
                     gpuSamples);
    }
    spdlog::info("{} frames, {} validation messages", frameNumber,
                 validationMessages.load());
    return uploadStatus;
}

}  // namespace

int main(int argc, char** argv) {
#ifdef VULKAN_LAYER_PATH
    // The validation layer comes from the vcpkg package, so point the loader at
    // it.
    _putenv_s("VK_ADD_LAYER_PATH", VULKAN_LAYER_PATH);
#endif
    Options options;
    options.frames        = parseCount(argc, argv, framesFlag);
    options.shaderPack    = parsePath(argc, argv, shadersFlag);
    options.cachePath     = parsePath(argc, argv, cacheFlag);
    options.describe      = parsePath(argc, argv, describeFlag).string();
    options.checkUploads  = hasFlag(argc, argv, uploadFlag);
    options.checkPipeline = hasFlag(argc, argv, pipelineFlag);
    options.checkFormats  = hasFlag(argc, argv, formatsFlag);
    options.checkShadows  = hasFlag(argc, argv, shadowsFlag);
    options.checkPrepass  = hasFlag(argc, argv, prepassFlag);
    options.checkTaa      = hasFlag(argc, argv, taaFlag);
    options.checkFrames   = hasFlag(argc, argv, ringFlag);
    options.checkQueries  = hasFlag(argc, argv, queriesFlag);
    options.checkImGui    = hasFlag(argc, argv, imguiCheckArg);
    options.imgui         = hasFlag(argc, argv, imguiArg);
    options.resizeEvery   = parseCount(argc, argv, resizeFlag);
    const int status      = run(options);
    if (status != 0) {
        return status;
    }
    return static_cast<int>(std::min(validationMessages.load(), maxExitCode));
}
