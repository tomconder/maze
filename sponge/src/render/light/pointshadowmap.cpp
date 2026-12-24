#include "render/light/pointshadowmap.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"
#include "gpu/pass.hpp"
#include "logging/log.hpp"
#include "render/light/reflectionprobe.hpp"

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/glm.hpp>

#include <cstdint>

namespace sponge::render {
using gpu::AssetManager;

PointShadowMap::PointShadowMap() :
    // One cube per light; the layer of face f of light l is l * 6 + f. The
    // values are distances to compare, not colour: nearest keeps a texel from
    // mixing a near and a far surface.
    cubeArray({ .name   = "Point shadows",
                .width  = faceSize,
                .height = faceSize,
                .layers = maxLights * 6,
                .format = gpu::ColorFormat::R16F,
                .kind   = gpu::LayerKind::CubeArray,
                .filter = gpu::LayerFilter::Nearest }) {
    shader = AssetManager::createShader({
        .name           = "pointshadow",
        .vertexShader   = "pointshadow.vert",
        .fragmentShader = "pointshadow.frag",
    });
    // Same vertex stage; the alpha test is its own program so the discard
    // does not turn off early-Z for the opaque meshes.
    maskedShader = AssetManager::createShader({
        .name           = "pointshadow_masked",
        .vertexShader   = "pointshadow.vert",
        .fragmentShader = "pointshadow_masked.frag",
    });
}

PointShadowMap::~PointShadowMap() = default;

void PointShadowMap::bind(const uint32_t light, const uint32_t face) const {
    // Cleared to the edge of the light's reach, so an empty direction reads
    // as lit. Not a clear call, whose colour is the global grey.
    gpu::beginPass({ .target     = cubeArray.attach(light * 6 + face),
                     .width      = faceSize,
                     .height     = faceSize,
                     .clearColor = std::array{ 1.F, 1.F, 1.F, 1.F },
                     .clearDepth = 1.F,
                     // The values are data: blending would mix them with the
                     // clear value.
                     .state = gpu::PipelineState{ .blend = false } });
}

void PointShadowMap::unbind() const {
    gpu::endPass();
}

void PointShadowMap::bindTexture(const uint8_t unit) const {
    gpu::bindTexture(unit, cubeArray.texture());
}

glm::mat4 PointShadowMap::faceViewProj(const glm::vec3& position,
                                       const uint32_t face, const float range) {
    // A 90 degree square view per face, in the orientation the cube map
    // lookup expects (the probe capture draws its faces the same way).
    return glm::perspectiveRH_ZO(glm::radians(90.F), 1.F, nearPlane, range) *
           ReflectionProbe::faceView(position, static_cast<int>(face));
}
}  // namespace sponge::render
