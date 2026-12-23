#include "querycheck.hpp"

#include "drawscene.hpp"
#include "rendercheck.hpp"
#include "samples.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <memory>

namespace skeleton {

namespace {

constexpr uint32_t heavyDraws    = 5000;
constexpr double   nanosPerMilli = 1e6;
constexpr double   sanityLimitMs = 1000.;
constexpr uint32_t resultWords   = 2;  // the value, then its availability

struct Proxy {
    float       left;
    float       bottom;
    float       right;
    float       top;
    float       depth;
    bool        visible;
    const char* what;
};

VkQueryPool makePool(VkDevice device, VkQueryType type, uint32_t count) {
    VkQueryPoolCreateInfo info{ VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
    info.queryType   = type;
    info.queryCount  = count;
    VkQueryPool pool = VK_NULL_HANDLE;
    vkCreateQueryPool(device, &info, nullptr, &pool);
    return pool;
}

// One value per query. False when a result is not available: after the fence
// of the submission every result must be.
bool readResults(VkDevice device, VkQueryPool pool, uint32_t count,
                 std::vector<uint64_t>& values) {
    std::vector<uint64_t> raw(static_cast<size_t>(count) * resultWords);
    const VkResult        result = vkGetQueryPoolResults(
        device, pool, 0, count, raw.size() * sizeof(uint64_t), raw.data(),
        resultWords * sizeof(uint64_t),
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    values.resize(count);
    bool available = result == VK_SUCCESS;
    for (uint32_t i = 0; i < count; i++) {
        values[i] = raw[i * resultWords];
        available = available && raw[i * resultWords + 1] != 0;
    }
    return available;
}

// Both images in the layouts of a render pass, cleared.
struct Pass {
    Image color;
    Image depth;
};

void beginPass(VkCommandBuffer commandBuffer, const Pass& pass) {
    const std::array<VkImageMemoryBarrier2, 2> toWrite{
        layoutBarrier(pass.color.image, VK_IMAGE_ASPECT_COLOR_BIT, 1,
                      VK_IMAGE_LAYOUT_UNDEFINED,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_PIPELINE_STAGE_2_NONE, 0,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
        layoutBarrier(pass.depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, 1,
                      VK_IMAGE_LAYOUT_UNDEFINED,
                      VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                      VK_PIPELINE_STAGE_2_NONE, 0,
                      VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                          VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                      VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                          VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT),
    };
    VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    dependency.imageMemoryBarrierCount = static_cast<uint32_t>(toWrite.size());
    dependency.pImageMemoryBarriers    = toWrite.data();
    vkCmdPipelineBarrier2(commandBuffer, &dependency);

    VkRenderingAttachmentInfo color{
        VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
    };
    color.imageView   = pass.color.view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo depth{
        VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
    };
    depth.imageView               = pass.depth.view;
    depth.imageLayout             = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth.loadOp                  = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp                 = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth.clearValue.depthStencil = { 1.F, 0 };
    VkRenderingInfo rendering{ VK_STRUCTURE_TYPE_RENDERING_INFO };
    rendering.renderArea           = { { 0, 0 }, { targetSide, targetSide } };
    rendering.layerCount           = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments    = &color;
    rendering.pDepthAttachment     = &depth;
    vkCmdBeginRendering(commandBuffer, &rendering);
}

// GPU milliseconds between two timestamps around `draws` draws of a quad, or
// a negative number when the result is not available.
double timeDraws(VkDevice device, GpuMemory& memory, const Draw& quad,
                 uint32_t draws, VkPipelineCache cache) {
    const VkExtent2D extent{ targetSide, targetSide };
    DrawScene scene(device, memory, quad, targetFormat, RenderTarget::Offscreen,
                    cache);
    if (!scene.valid()) {
        return -1.;
    }
    Pass        pass{ memory.createImage(extent, targetFormat),
                      memory.createDepthImage(extent, depthFormat) };
    VkQueryPool pool = makePool(device, VK_QUERY_TYPE_TIMESTAMP, 2);

    memory.submitAndWait([&](VkCommandBuffer commandBuffer) {
        vkCmdResetQueryPool(commandBuffer, pool, 0, 2);
        vkCmdWriteTimestamp2(commandBuffer,
                             VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool, 0);
        beginPass(commandBuffer, pass);
        for (uint32_t i = 0; i < draws; i++) {
            scene.record(commandBuffer, extent);
        }
        vkCmdEndRendering(commandBuffer);
        vkCmdWriteTimestamp2(commandBuffer,
                             VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool, 1);
    });

    std::vector<uint64_t> ticks;
    const bool            available = readResults(device, pool, 2, ticks);
    vkDestroyQueryPool(device, pool, nullptr);
    memory.destroy(pass.color);
    memory.destroy(pass.depth);
    if (!available) {
        return -1.;
    }
    const uint32_t bits = memory.timestampBits();
    const uint64_t mask = bits >= 64 ? ~0ULL : (1ULL << bits) - 1;
    const uint64_t span = (ticks[1] - ticks[0]) & mask;
    return static_cast<double>(span) * memory.timestampPeriod() / nanosPerMilli;
}

bool checkTimestamps(VkDevice device, GpuMemory& memory,
                     const std::vector<ShaderModule>& shaders,
                     VkPipelineCache                  cache) {
    if (memory.timestampBits() == 0) {
        spdlog::error("The queue has no timestamps");
        return false;
    }
    auto quad = quadDraw(shaders, { targetSide, targetSide });
    if (!quad) {
        return false;
    }
    // The pass has a depth attachment, so the pipeline needs its format.
    quad->state.depth  = DepthMode::LessAndWrite;
    const double empty = timeDraws(device, memory, *quad, 0, cache);
    const double heavy = timeDraws(device, memory, *quad, heavyDraws, cache);
    const bool   ok    = empty >= 0. && heavy > empty && heavy < sanityLimitMs;
    spdlog::info("Query check: timestamps empty {:.4f} ms, {} draws {:.4f} ms "
                 "(period {} ns) {}",
                 empty, heavyDraws, heavy, memory.timestampPeriod(),
                 ok ? "ok" : "FAILED");
    return ok;
}

bool checkOcclusion(VkDevice device, GpuMemory& memory,
                    const std::vector<ShaderModule>& shaders,
                    VkPipelineCache                  cache) {
    const VkExtent2D extent{ targetSide, targetSide };
    auto             wall = quadDraw(shaders, extent, redColor, middleDepth);
    if (!wall) {
        return false;
    }
    wall->state.depth = DepthMode::LessAndWrite;

    constexpr float behind = 0.7F;
    constexpr float front  = 0.3F;
    // The wall covers x 16 to 112 and y 10 to 40 at depth 0.5.
    const std::array<Proxy, 5>              proxies{ {
        { 40, 15, 90, 35, behind, false, "behind the wall" },
        { 40, 15, 90, 35, front, true, "in front of the wall" },
        { 0, 0, 12, 8, behind, true, "beside the wall" },
        { 100, 15, 125, 35, behind, true, "half behind the wall" },
        { 200, 15, 210, 35, front, false, "outside the screen" },
    } };
    std::vector<std::unique_ptr<DrawScene>> scenes;
    DrawScene wallScene(device, memory, *wall, targetFormat,
                        RenderTarget::Offscreen, cache);
    bool      ok = wallScene.valid();
    for (const Proxy& proxy : proxies) {
        const auto draw =
            occlusionProxyDraw(shaders, extent, proxy.left, proxy.bottom,
                               proxy.right, proxy.top, proxy.depth);
        if (!draw) {
            return false;
        }
        scenes.push_back(
            std::make_unique<DrawScene>(device, memory, *draw, targetFormat,
                                        RenderTarget::Offscreen, cache));
        ok = ok && scenes.back()->valid();
    }
    if (!ok) {
        return false;
    }

    const auto  count = static_cast<uint32_t>(proxies.size());
    Pass        pass{ memory.createImage(extent, targetFormat),
                      memory.createDepthImage(extent, depthFormat) };
    VkQueryPool pool = makePool(device, VK_QUERY_TYPE_OCCLUSION, count);
    memory.submitAndWait([&](VkCommandBuffer commandBuffer) {
        vkCmdResetQueryPool(commandBuffer, pool, 0, count);
        beginPass(commandBuffer, pass);
        wallScene.record(commandBuffer, extent);
        for (uint32_t i = 0; i < count; i++) {
            vkCmdBeginQuery(commandBuffer, pool, i, 0);
            scenes[i]->record(commandBuffer, extent);
            vkCmdEndQuery(commandBuffer, pool, i);
        }
        vkCmdEndRendering(commandBuffer);
    });

    std::vector<uint64_t> samples;
    const bool            available = readResults(device, pool, count, samples);
    ok                              = available;
    for (uint32_t i = 0; i < count; i++) {
        const bool seen = samples[i] > 0;
        if (seen != proxies[i].visible) {
            spdlog::warn("Occlusion proxy {} counted {} samples",
                         proxies[i].what, samples[i]);
            ok = false;
        }
    }
    spdlog::info("Query check: occlusion {}", ok ? "ok" : "FAILED");
    vkDestroyQueryPool(device, pool, nullptr);
    memory.destroy(pass.color);
    memory.destroy(pass.depth);
    return ok;
}

}  // namespace

bool checkQueries(VkDevice device, GpuMemory& memory,
                  const std::vector<ShaderModule>& shaders,
                  VkPipelineCache                  cache) {
    const bool timestamps = checkTimestamps(device, memory, shaders, cache);
    const bool occlusion  = checkOcclusion(device, memory, shaders, cache);
    return timestamps && occlusion;
}

}  // namespace skeleton
