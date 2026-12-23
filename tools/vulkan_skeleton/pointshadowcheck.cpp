#include "pointshadowcheck.hpp"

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

constexpr uint32_t faceSide       = 128;
constexpr uint32_t cubeFacesCount = 6;
constexpr uint32_t lightSlot      = 1;
constexpr uint32_t cubeCount      = 2;
constexpr uint32_t arrayLayers    = cubeCount * cubeFacesCount;
// Face order of a cube map: +x, -x, +y, -y, +z, -z.
constexpr uint32_t minusZFace = 5;
constexpr uint32_t faceLayer(CubeFace face) {
    return lightSlot * cubeFacesCount + static_cast<uint32_t>(face);
}
constexpr uint32_t litLayer          = faceLayer(CubeFace::NegativeZ);
constexpr VkFormat distanceFormat    = VK_FORMAT_R16_SFLOAT;
constexpr size_t   distanceBytes     = 2;
constexpr float    clearDistance     = 1.F;  // the edge of the light's reach
constexpr float    wallZ             = 0.F;
constexpr float    straightOccluderZ = 15.F;
constexpr float    distanceTolerance = 3e-3F;
constexpr int      litMargin         = 6;

float distanceTo(const std::array<float, 3>& point,
                 const std::array<float, 3>& light = pointLightPosition) {
    return std::sqrt((point[0] - light[0]) * (point[0] - light[0]) +
                     (point[1] - light[1]) * (point[1] - light[1]) +
                     (point[2] - light[2]) * (point[2] - light[2])) /
           pointLightRange;
}

// Renders the faces. Every layer is cleared to the far value; only `drawnLayer`
// gets the casters.
bool renderCube(VkDevice device, GpuMemory& memory, const Image& cube,
                std::span<const Draw> casters, uint32_t drawnLayer,
                VkPipelineCache cache) {
    const VkExtent2D                        extent{ faceSide, faceSide };
    std::vector<std::unique_ptr<DrawScene>> scenes;
    for (const Draw& caster : casters) {
        scenes.push_back(
            std::make_unique<DrawScene>(device, memory, caster, distanceFormat,
                                        RenderTarget::Offscreen, cache));
        if (!scenes.back()->valid()) {
            return false;
        }
    }

    std::vector<VkImageView> views;
    for (uint32_t layer = 0; layer < arrayLayers; layer++) {
        views.push_back(memory.createLayerView(cube, layer));
    }
    Image depth = memory.createDepthImage(extent, depthFormat);

    memory.submitAndWait([&](VkCommandBuffer commandBuffer) {
        const std::array<VkImageMemoryBarrier2, 2> toWrite{
            layoutBarrier(cube.image, VK_IMAGE_ASPECT_COLOR_BIT, cube.layers,
                          VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_PIPELINE_STAGE_2_NONE, 0,
                          VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
            layoutBarrier(depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, 1,
                          VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                          VK_PIPELINE_STAGE_2_NONE, 0,
                          VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                              VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                          VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                              VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT),
        };
        VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        dependency.imageMemoryBarrierCount =
            static_cast<uint32_t>(toWrite.size());
        dependency.pImageMemoryBarriers = toWrite.data();
        vkCmdPipelineBarrier2(commandBuffer, &dependency);

        for (uint32_t layer = 0; layer < arrayLayers; layer++) {
            VkRenderingAttachmentInfo color{
                VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
            };
            color.imageView   = views[layer];
            color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color.loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
            color.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
            color.clearValue.color.float32[0] = clearDistance;
            VkRenderingAttachmentInfo depthAttachment{
                VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO
            };
            depthAttachment.imageView = depth.view;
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
            const bool drawn               = layer == drawnLayer;
            if (drawn) {
                rendering.pDepthAttachment = &depthAttachment;
            }
            vkCmdBeginRendering(commandBuffer, &rendering);
            if (drawn) {
                for (const auto& scene : scenes) {
                    scene->record(commandBuffer, extent);
                }
            }
            vkCmdEndRendering(commandBuffer);
        }

        const VkImageMemoryBarrier2 toRead =
            layoutBarrier(cube.image, VK_IMAGE_ASPECT_COLOR_BIT, cube.layers,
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
    memory.destroy(depth);
    return true;
}

float distanceAt(const std::vector<std::byte>& bytes, uint32_t layer,
                 uint32_t column, uint32_t row) {
    uint16_t     bits = 0;
    const size_t at =
        ((static_cast<size_t>(layer) * faceSide + row) * faceSide + column) *
        distanceBytes;
    std::memcpy(&bits, &bytes[at], sizeof(bits));
    return halfToFloat(bits);
}

// The stored distances: the occluder in the middle of the lit face, the wall
// around it, nothing in the other faces and the other cube.
bool checkDistances(GpuMemory& memory, const Image& cube) {
    std::vector<std::byte> bytes(static_cast<size_t>(arrayLayers) * faceSide *
                                 faceSide * distanceBytes);
    memory.download(cube, bytes);

    constexpr uint32_t middle   = faceSide / 2;
    constexpr uint32_t nearEdge = 4;
    // The texel (4, 64) looks at x = Lx + (1 - 2 * 4.5 / 128) * d on the wall.
    const float d        = pointLightPosition[2] - wallZ;
    const float ndc      = (static_cast<float>(nearEdge) + 0.5F) * 2.F /
                               static_cast<float>(faceSide) -
                           1.F;
    const float wallX    = pointLightPosition[0] - ndc * d;
    const float wallDist = distanceTo({ wallX, pointLightPosition[1], wallZ });
    // The corner texel looks at (Lx + c * d, Ly + c * d) on the wall, with c
    // the offset of the first texel centre.
    const float cornerOffset =
        (1.F - 0.5F * 2.F / static_cast<float>(faceSide)) * d;
    const float cornerDist =
        distanceTo({ pointLightPosition[0] + cornerOffset,
                     pointLightPosition[1] + cornerOffset, wallZ });
    const float occluderDist = distanceTo(
        { pointLightPosition[0], pointLightPosition[1], straightOccluderZ });

    struct Expectation {
        uint32_t    layer;
        uint32_t    column;
        uint32_t    row;
        float       expected;
        const char* what;
    };
    const std::array<Expectation, 5> expectations{ {
        { litLayer, middle, middle, occluderDist, "occluder" },
        { litLayer, nearEdge, middle, wallDist, "wall" },
        { litLayer - 1, middle, middle, clearDistance, "+z face" },
        { minusZFace, middle, middle, clearDistance, "other cube" },
        { litLayer, 0, 0, cornerDist, "corner" },
    } };
    bool                             ok = true;
    for (const Expectation& e : expectations) {
        const float actual = distanceAt(bytes, e.layer, e.column, e.row);
        if (std::abs(actual - e.expected) > distanceTolerance) {
            spdlog::warn(
                "Point shadow {} (layer {}, {}, {}) is {}, expected {}", e.what,
                e.layer, e.column, e.row, actual, e.expected);
            ok = false;
        }
    }
    return ok;
}

// One light looking at the sample surface through one face of its cube map.
struct FaceCase {
    const char*          name;
    CubeFace             face;
    std::array<float, 3> toSurface;  // from the light to the probe point
    float                occluderHalf;
    uint32_t litX;  // a lit probe, not at a grazing angle to the light
};

constexpr std::array<float, 3>    probePoint = { 64.F, 25.F, 0.F };
constexpr std::array<FaceCase, 7> faceCases{ {
    // Straight on, the light over the probe point.
    { "-z straight", CubeFace::NegativeZ, { 0.F, 0.F, -30.F }, 8.F, 30 },
    // Every other axis offset is non zero, so a mirrored or transposed face
    // looks somewhere else.
    { "+x", CubeFace::PositiveX, { 30.F, 6.F, -8.F }, 4.F, 30 },
    { "-x", CubeFace::NegativeX, { -30.F, 6.F, -8.F }, 4.F, 96 },
    { "+y", CubeFace::PositiveY, { 6.F, 30.F, -8.F }, 4.F, 30 },
    { "-y", CubeFace::NegativeY, { 6.F, -30.F, -8.F }, 4.F, 30 },
    { "+z", CubeFace::PositiveZ, { 6.F, 5.F, 30.F }, 4.F, 30 },
    { "-z", CubeFace::NegativeZ, { 6.F, 5.F, -30.F }, 4.F, 30 },
} };

std::array<float, 3> lightOf(const FaceCase& c) {
    return { probePoint[0] - c.toSurface[0], probePoint[1] - c.toSurface[1],
             probePoint[2] - c.toSurface[2] };
}

// Lights the sample from slot 1 and looks at a point under the occluder and at
// a point away from it.
bool checkLighting(VkDevice device, GpuMemory& memory,
                   const std::vector<ShaderModule>& shaders,
                   VkPipelineCache cache, const Image& cube, VkSampler sampler,
                   const ShaderModule& pbrFragment, const FaceCase& c) {
    const std::array<float, 3> light = lightOf(c);
    DummyResources dummies = makeDummies(memory, pbrFragment, sampler);
    dummies.textures["pointShadowMap"] = { &cube, sampler };

    const auto makeStorage = [&](const auto& values) {
        Buffer buffer =
            memory.createBuffer(values.size() * sizeof(values[0]),
                                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                    VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                MemoryKind::DeviceLocal);
        memory.upload(buffer, std::as_bytes(std::span(values)));
        return buffer;
    };
    Buffer lights  = makeStorage(pointLightBufferData(lightSlot, light));
    Buffer grid    = makeStorage(pointLightGridData());
    Buffer indices = makeStorage(pointLightIndexData(lightSlot));
    dummies.bufferPointers["lightBuffer"]  = &lights;
    dummies.bufferPointers["lightGrid"]    = &grid;
    dummies.bufferPointers["lightIndices"] = &indices;

    const VkExtent2D    extent{ targetSide, targetSide };
    const PbrPointLight noShadows{ lightSlot, 0, light };
    const PbrPointLight withShadows{ lightSlot, cubeCount, light };
    const auto          unshadowed =
        pbrDraw(shaders, extent, dummies.textures, dummies.bufferPointers,
                nullptr, &noShadows);
    const auto shadowed =
        pbrDraw(shaders, extent, dummies.textures, dummies.bufferPointers,
                nullptr, &withShadows);

    bool ok = unshadowed && shadowed;
    if (ok) {
        std::vector<std::byte> baseline;
        ok = renderAndRead(device, memory, std::span(&*unshadowed, 1),
                           RenderTarget::Offscreen, targetFormat, texelBytes,
                           cache, baseline);
        const auto colorAt = [&](uint32_t x, uint32_t row) {
            Color color{};
            if (ok) {
                for (size_t k = 0; k < texelBytes; k++) {
                    color[k] = std::to_integer<uint8_t>(
                        baseline[(row * targetSide + x) * texelBytes + k]);
                }
            }
            return color;
        };
        constexpr uint32_t         shadowedX = 64;
        const uint32_t             litX      = c.litX;
        constexpr uint32_t         row       = 25;
        const Color                ambient   = { 25, 0, 0, 255 };
        const Color                litColor  = colorAt(litX, row);
        const std::array<Probe, 2> probes{ {
            { litX, row, litColor, litMargin },
            { shadowedX, row, ambient, litMargin },
        } };
        const Color                unshadowedCentre = colorAt(shadowedX, row);
        spdlog::info("Point shadow {}: lit {} {} {}, centre {} {} {}", c.name,
                     litColor[0], litColor[1], litColor[2], unshadowedCentre[0],
                     unshadowedCentre[1], unshadowedCentre[2]);
        // Without this the shadowed probe could pass by being dark anyway.
        if (std::abs(unshadowedCentre[0] - ambient[0]) <= litMargin) {
            spdlog::warn("Point shadow {}: the unshadowed centre is as dark as "
                         "the shadow",
                         c.name);
            ok = false;
        }
        const std::string label =
            std::string("pbr with point shadow ") + c.name;
        ok = checkDraw(device, memory, std::span(&*shadowed, 1), label.c_str(),
                       probes, cache) &&
             ok;
    }
    for (Buffer* buffer : { &lights, &grid, &indices }) {
        memory.destroy(*buffer);
    }
    destroyDummies(memory, dummies);
    return ok;
}

// Fills the layer of the face with the wall and the occluder.
bool renderCase(VkDevice device, GpuMemory& memory,
                const std::vector<ShaderModule>& shaders, VkPipelineCache cache,
                const Image& cube, const FaceCase& c) {
    constexpr float            wallLeft   = 0.F;
    constexpr float            wallRight  = 128.F;
    constexpr float            wallBottom = -20.F;
    constexpr float            wallTop    = 70.F;
    const std::array<float, 3> light      = lightOf(c);
    const std::array<float, 3> centre = { light[0] + 0.5F * c.toSurface[0],
                                          light[1] + 0.5F * c.toSurface[1],
                                          light[2] + 0.5F * c.toSurface[2] };
    const auto                 wall =
        pointShadowCasterDraw(shaders, c.face, light, wallLeft, wallBottom,
                              wallRight, wallTop, wallZ);
    const auto occluder = pointShadowCasterDraw(
        shaders, c.face, light, centre[0] - c.occluderHalf,
        centre[1] - c.occluderHalf, centre[0] + c.occluderHalf,
        centre[1] + c.occluderHalf, centre[2]);
    if (!wall || !occluder) {
        spdlog::error("point shadow shaders are not in the pack");
        return false;
    }
    const std::array<Draw, 2> casters{ *wall, *occluder };
    return renderCube(device, memory, cube, casters, faceLayer(c.face), cache);
}

}  // namespace

bool checkPointShadows(VkDevice device, GpuMemory& memory,
                       const std::vector<ShaderModule>& shaders,
                       VkPipelineCache                  cache) {
    const ShaderModule* pbrFragment = nullptr;
    for (const ShaderModule& shader : shaders) {
        if (shader.name == "pbr.frag") {
            pbrFragment = &shader;
        }
    }
    if (pbrFragment == nullptr) {
        spdlog::error("pbr.frag is not in the pack");
        return false;
    }

    VkSamplerCreateInfo samplerInfo{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    samplerInfo.magFilter    = VK_FILTER_NEAREST;
    samplerInfo.minFilter    = VK_FILTER_NEAREST;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler        = VK_NULL_HANDLE;
    vkCreateSampler(device, &samplerInfo, nullptr, &sampler);

    Image cube = memory.createImage({ faceSide, faceSide }, distanceFormat,
                                    arrayLayers, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY);
    bool  ok   = true;
    for (size_t i = 0; i < faceCases.size(); i++) {
        const FaceCase& c = faceCases[i];
        if (!renderCase(device, memory, shaders, cache, cube, c)) {
            ok = false;
            continue;
        }
        if (i == 0) {
            const bool distances = checkDistances(memory, cube);
            spdlog::info("Point shadow check: distances {}",
                         distances ? "ok" : "FAILED");
            ok = ok && distances;
        }
        ok = checkLighting(device, memory, shaders, cache, cube, sampler,
                           *pbrFragment, c) &&
             ok;
    }

    vkDestroySampler(device, sampler, nullptr);
    memory.destroy(cube);
    return ok;
}

}  // namespace skeleton
