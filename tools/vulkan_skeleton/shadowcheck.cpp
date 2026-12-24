#include "shadowcheck.hpp"

#include "drawscene.hpp"
#include "rendercheck.hpp"
#include "samples.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <cmath>
#include <cstring>
#include <memory>

namespace skeleton {

namespace {

constexpr uint32_t shadowSide    = 128;
constexpr uint32_t cascadeLayers = 2;
constexpr size_t   momentBytes   = 16;  // RGBA32F
constexpr VkFormat momentFormat  = VK_FORMAT_R32G32B32A32_SFLOAT;
constexpr float    evsmExponent  = 40.F;  // evsmExponent in shadows.slang
constexpr double   relative      = 1e-3;

// What the moment pass clears to: the moments of the far plane.
std::array<float, 4> farMoments() {
    return { static_cast<float>(std::exp(evsmExponent)),
             static_cast<float>(std::exp(2.0 * evsmExponent)),
             static_cast<float>(-std::exp(-evsmExponent)),
             static_cast<float>(std::exp(-2.0 * evsmExponent)) };
}

// Draws casters[i] into layer i. Leaves the array in SHADER_READ_ONLY_OPTIMAL.
bool renderMoments(VkDevice device, GpuMemory& memory, const Image& moments,
                   std::span<const Draw> casters, VkPipelineCache cache) {
    const VkExtent2D                        extent{ shadowSide, shadowSide };
    std::vector<std::unique_ptr<DrawScene>> scenes;
    for (const Draw& caster : casters) {
        scenes.push_back(
            std::make_unique<DrawScene>(device, memory, caster, momentFormat,
                                        RenderTarget::Offscreen, cache));
        if (!scenes.back()->valid()) {
            return false;
        }
    }

    std::vector<VkImageView> views;
    std::vector<Image>       depths;
    for (uint32_t layer = 0; layer < casters.size(); layer++) {
        views.push_back(memory.createLayerView(moments, layer));
        depths.push_back(memory.createDepthImage(extent, depthFormat));
    }

    const auto far = farMoments();
    memory.submitAndWait([&](VkCommandBuffer commandBuffer) {
        std::vector<VkImageMemoryBarrier2> toWrite;
        toWrite.push_back(layoutBarrier(
            moments.image, VK_IMAGE_ASPECT_COLOR_BIT, moments.layers,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_NONE, 0,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT));
        for (const Image& depth : depths) {
            toWrite.push_back(layoutBarrier(
                depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, 1,
                VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_NONE, 0,
                VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                    VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT));
        }
        VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        dependency.imageMemoryBarrierCount =
            static_cast<uint32_t>(toWrite.size());
        dependency.pImageMemoryBarriers = toWrite.data();
        vkCmdPipelineBarrier2(commandBuffer, &dependency);

        for (size_t layer = 0; layer < casters.size(); layer++) {
            VkRenderingAttachmentInfo color{
                VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
            };
            color.imageView   = views[layer];
            color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color.loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
            color.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
            std::memcpy(color.clearValue.color.float32, far.data(),
                        sizeof(far));
            VkRenderingAttachmentInfo depthAttachment{
                VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
            };
            depthAttachment.imageView = depths[layer].view;
            depthAttachment.imageLayout =
                VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            depthAttachment.loadOp  = VK_ATTACHMENT_LOAD_OP_CLEAR;
            depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            depthAttachment.clearValue.depthStencil = { 1.F, 0 };
            VkRenderingInfo rendering{ VK_STRUCTURE_TYPE_RENDERING_INFO };
            rendering.renderArea           = { { 0, 0 }, extent };
            rendering.layerCount           = 1;
            rendering.colorAttachmentCount = 1;
            rendering.pColorAttachments    = &color;
            rendering.pDepthAttachment     = &depthAttachment;
            vkCmdBeginRendering(commandBuffer, &rendering);
            scenes[layer]->record(commandBuffer, extent);
            vkCmdEndRendering(commandBuffer);
        }

        const VkImageMemoryBarrier2 toRead = layoutBarrier(
            moments.image, VK_IMAGE_ASPECT_COLOR_BIT, moments.layers,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers    = &toRead;
        vkCmdPipelineBarrier2(commandBuffer, &dependency);
    });

    for (VkImageView& view : views) {
        memory.destroy(view);
    }
    for (Image& depth : depths) {
        memory.destroy(depth);
    }
    return true;
}

// The first moment (the positive warp) at a texel of one layer.
float firstMoment(const std::vector<std::byte>& texels, uint32_t layer,
                  uint32_t x, uint32_t row) {
    const size_t at =
        ((static_cast<size_t>(layer) * shadowSide + row) * shadowSide + x) *
        momentBytes;
    float value = 0.F;
    std::memcpy(&value, &texels[at], sizeof(value));
    return value;
}

bool near(float actual, double expected) {
    return std::abs(actual - expected) <= relative * std::abs(expected);
}

}  // namespace

bool checkShadows(VkDevice device, GpuMemory& memory,
                  const std::vector<ShaderModule>& shaders,
                  VkPipelineCache                  cache) {
    const VkExtent2D extent{ shadowSide, shadowSide };

    // Cascade 0 has a wide caster, cascade 1 a narrow one, so a layer mix-up
    // shows in the moments.
    const auto wide = shadowCasterDraw(shaders, extent, 48.F, 15.F, 80.F, 35.F);
    const auto narrow =
        shadowCasterDraw(shaders, extent, 60.F, 20.F, 68.F, 30.F);
    if (!wide || !narrow) {
        spdlog::error("shadow shaders are not in the pack");
        return false;
    }
    const std::array<Draw, cascadeLayers> casters{ *wide, *narrow };

    Image moments = memory.createImage(extent, momentFormat, cascadeLayers,
                                       VK_IMAGE_VIEW_TYPE_2D_ARRAY);
    bool  ok      = renderMoments(device, memory, moments, casters, cache);

    if (ok) {
        std::vector<std::byte> texels(static_cast<size_t>(cascadeLayers) *
                                      shadowSide * shadowSide * momentBytes);
        memory.download(moments, texels);
        const double casterMoment = std::exp(evsmExponent * casterDepth);
        const double farMoment    = std::exp(evsmExponent);
        // Rows count from the bottom of the picture. Layer 0 covers x 48 to 80
        // and y 15 to 35, layer 1 covers x 60 to 68 and y 20 to 30.
        const bool layer0 =
            near(firstMoment(texels, 0, 52, 25), casterMoment) &&
            near(firstMoment(texels, 0, 20, 25), farMoment) &&
            near(firstMoment(texels, 0, 52, 5), farMoment);
        const bool layer1 =
            near(firstMoment(texels, 1, 64, 25), casterMoment) &&
            near(firstMoment(texels, 1, 52, 25), farMoment);
        spdlog::info("Shadow check: moments layer 0 {}, layer 1 {}",
                     layer0 ? "ok" : "FAILED", layer1 ? "ok" : "FAILED");
        ok = layer0 && layer1;
    }

    // Light the pbr sample with the moments as its shadow map.
    VkSamplerCreateInfo samplerInfo{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    samplerInfo.magFilter    = VK_FILTER_NEAREST;
    samplerInfo.minFilter    = VK_FILTER_NEAREST;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler        = VK_NULL_HANDLE;
    vkCreateSampler(device, &samplerInfo, nullptr, &sampler);

    const ShaderModule* pbrFragment = nullptr;
    for (const ShaderModule& shader : shaders) {
        if (shader.name == "pbr.frag") {
            pbrFragment = &shader;
        }
    }
    if (ok && pbrFragment != nullptr) {
        DummyResources dummies = makeDummies(memory, *pbrFragment, sampler);
        dummies.textures["shadowMap"] = { &moments, sampler };

        PbrShadow shadow;
        shadow.cascades   = cascadeLayers;
        shadow.lightSpace = shadowLightSpace(extent);
        const auto lit    = pbrDraw(shaders, extent, dummies.textures,
                                    dummies.bufferPointers, &shadow);
        if (lit) {
            constexpr Color litRed   = { 255, 41, 41, 255 };
            constexpr Color shadowed = { 25, 0, 0, 255 };
            constexpr int   margin   = 6;
            // The caster covers rows 15 to 35. Rows 12 and 38 are the same
            // distance from the sample's centre, so the specular term is the
            // same.
            constexpr std::array<Probe, 3> probes{ {
                { 64, 38, litRed, margin },
                { 64, 12, litRed, margin },
                { 64, 25, shadowed, margin },
            } };
            ok = checkDraw(device, memory, std::span(&*lit, 1),
                           "pbr with cascade shadow", probes, cache) &&
                 ok;
        } else {
            ok = false;
        }
        destroyDummies(memory, dummies);
    } else {
        ok = false;
    }

    vkDestroySampler(device, sampler, nullptr);
    memory.destroy(moments);
    return ok;
}

}  // namespace skeleton
