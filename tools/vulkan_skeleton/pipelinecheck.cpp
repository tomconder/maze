#include "pipelinecheck.hpp"

#include "drawscene.hpp"
#include "rendercheck.hpp"
#include "samples.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>

namespace skeleton {

namespace {

constexpr size_t               quadFloatsPerVertex = 2;
constexpr float                nearDepth           = 0.2F;
constexpr float                farDepth            = 0.8F;
constexpr std::array<float, 4> blueFloat           = { 0.F, 0.F, 1.F, 1.F };
constexpr std::array<float, 4> greenFloat          = { 0.F, 1.F, 0.F, 1.F };
constexpr int                  litMargin           = 6;

constexpr Color clear   = { 0, 0, 0, 0 };
constexpr Color red     = { 255, 0, 0, 255 };
constexpr Color green   = { 0, 255, 0, 255 };
constexpr Color blue    = { 0, 0, 255, 255 };
constexpr Color white   = { 255, 255, 255, 255 };
constexpr Color darkRed = { 25, 0, 0, 255 };

}  // namespace

bool checkPipeline(VkDevice device, GpuMemory& memory,
                   const std::vector<ShaderModule>& shaders,
                   VkPipelineCache                  cache) {
    const VkExtent2D extent{ targetSide, targetSide };

    // The rectangle spans y 10 to 40 and x 16 to 112. Probe rows count from the
    // bottom of the picture: 25 is inside, 102 is where a flipped picture
    // would put it.
    const auto quad = quadDraw(shaders, extent);
    if (!quad) {
        spdlog::error("quad shaders are not in the pack");
        return false;
    }
    constexpr std::array<Probe, 3> quadProbes{ {
        { 64, 25, red },
        { 64, 102, clear },
        { 64, 0, clear },
    } };
    bool ok = checkDraw(device, memory, std::span(&*quad, 1), "quad",
                        quadProbes, cache);

    // Culling uses the same winding rule in both targets: a face that is
    // counter clockwise in the picture is a front face.
    Draw culled       = *quad;
    culled.state.cull = CullMode::Back;
    ok                = checkDraw(device, memory, std::span(&culled, 1),
                                  "quad front, cull back", quadProbes, cache) &&
                        ok;
    Draw backFace     = culled;
    reverseWinding(backFace, quadFloatsPerVertex);
    constexpr std::array<Probe, 1> hiddenProbes{ { { 64, 25, clear } } };
    ok = checkDraw(device, memory, std::span(&backFace, 1),
                   "quad back, cull back", hiddenProbes, cache) &&
         ok;

    // The near rectangle is drawn first and the far one second. With depth
    // test on, the near one stays.
    const auto near = quadDraw(shaders, extent, blueFloat, nearDepth);
    const auto far  = quadDraw(shaders, extent, greenFloat, farDepth);
    if (near && far) {
        std::array<Draw, 2> layers{ *near, *far };
        for (Draw& layer : layers) {
            layer.state.depth = DepthMode::LessAndWrite;
        }
        constexpr std::array<Probe, 1> nearProbes{ { { 64, 25, blue } } };
        ok = checkDraw(device, memory, layers, "depth near over far",
                       nearProbes, cache) &&
             ok;
    }

    // A 2x2 texture: row 0 is green and blue, row 1 is red and white.
    const std::array<uint8_t, 16> texels = {
        green[0], green[1], green[2], green[3], blue[0], blue[1],
        blue[2],  blue[3],  red[0],   red[1],   red[2],  red[3],
        white[0], white[1], white[2], white[3],
    };
    Image texture = memory.createImage({ 2, 2 }, VK_FORMAT_R8G8B8A8_UNORM);
    memory.upload(texture, std::as_bytes(std::span(texels)));

    VkSamplerCreateInfo samplerInfo{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    samplerInfo.magFilter    = VK_FILTER_NEAREST;
    samplerInfo.minFilter    = VK_FILTER_NEAREST;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler        = VK_NULL_HANDLE;
    vkCreateSampler(device, &samplerInfo, nullptr, &sampler);

    // Texture row 0 sits at the bottom edge, so the left column reads green
    // then red going up, and the right column blue then white.
    const auto sprite = spriteDraw(shaders, extent, texture, sampler);
    if (sprite) {
        constexpr std::array<Probe, 5> spriteProbes{ {
            { 30, 12, green },
            { 100, 12, blue },
            { 30, 38, red },
            { 100, 38, white },
            { 64, 102, clear },
        } };
        ok = checkDraw(device, memory, std::span(&*sprite, 1), "sprite",
                       spriteProbes, cache) &&
             ok;
    } else {
        spdlog::error("sprite shaders are not in the pack");
        ok = false;
    }

    // Text over a green rectangle. The coverage texture has one texel for
    // each of four coverage patterns. With white text, result = coverage +
    // green * (1 - coverage), per channel. Alpha is always 1 because the
    // shader writes 1 to the second output, as in GL.
    constexpr std::array<uint8_t, 16> coverageTexels = {
        255, 255, 255, 255,  // full coverage: white
        0,   0,   0,   255,  // none: the green stays
        255, 0,   0,   255,  // red channel only: yellow
        0,   0,   255, 255,  // blue channel only: cyan
    };
    Image coverage = memory.createImage({ 2, 2 }, VK_FORMAT_R8G8B8A8_UNORM);
    memory.upload(coverage, std::as_bytes(std::span(coverageTexels)));
    const auto backdrop = quadDraw(shaders, extent, greenFloat);
    const auto text     = textDraw(shaders, extent, coverage, sampler);
    if (backdrop && text) {
        const std::array<Draw, 2>      layers{ *backdrop, *text };
        constexpr Color                yellow = { 255, 255, 0, 255 };
        constexpr Color                cyan   = { 0, 255, 255, 255 };
        constexpr std::array<Probe, 4> textProbes{ {
            { 30, 12, white },
            { 100, 12, green },
            { 30, 38, yellow },
            { 100, 38, cyan },
        } };
        ok = checkDraw(device, memory, layers, "text dual source", textProbes,
                       cache) &&
             ok;
    } else {
        spdlog::error("text shaders are not in the pack");
        ok = false;
    }
    memory.destroy(coverage);

    // pbr: a lit red surface, front face and back face. The shader flips the
    // normal of a back face, so the back face gets no light. That checks that
    // SV_IsFrontFace agrees with the front face rule in both targets.
    const ShaderModule* pbrFragment = nullptr;
    for (const ShaderModule& shader : shaders) {
        if (shader.name == "pbr.frag") {
            pbrFragment = &shader;
        }
    }
    if (pbrFragment != nullptr) {
        DummyResources dummies = makeDummies(memory, *pbrFragment, sampler);
        const auto     lit =
            pbrDraw(shaders, extent, dummies.textures, dummies.bufferPointers);
        if (lit) {
            Draw unlit = *lit;
            reverseWinding(unlit, pbrFloatsPerVertex);
            constexpr Color                litRed = { 255, 41, 41, 255 };
            constexpr std::array<Probe, 2> litProbes{ {
                { 64, 25, litRed, litMargin },
                { 64, 102, clear },
            } };
            ok = checkDraw(device, memory, std::span(&*lit, 1),
                           "pbr front face", litProbes, cache) &&
                 ok;
            constexpr std::array<Probe, 1> darkProbes{ {
                { 64, 25, darkRed, litMargin },
            } };
            ok = checkDraw(device, memory, std::span(&unlit, 1),
                           "pbr back face", darkProbes, cache) &&
                 ok;
        } else {
            ok = false;
        }
        destroyDummies(memory, dummies);
    } else {
        spdlog::error("pbr shaders are not in the pack");
        ok = false;
    }

    vkDestroySampler(device, sampler, nullptr);
    memory.destroy(texture);
    return ok;
}

}  // namespace skeleton
