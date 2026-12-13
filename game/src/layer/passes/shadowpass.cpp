#include "layer/passes/shadowpass.hpp"

#include "debug/profiler.hpp"
#include "layer/passes/gpupass.hpp"
#include "platform/opengl/scene/mesh.hpp"
#include "scene/frustum.hpp"
#include "scene/light.hpp"

#include <algorithm>
#include <span>

namespace game::layer::passes {
using sponge::platform::opengl::debug::GpuTimer;
using sponge::platform::opengl::renderer::Shader;
using sponge::platform::opengl::scene::AlphaPass;
using sponge::platform::opengl::scene::PointShadowMap;
using sponge::platform::opengl::scene::ShadowMap;

Shadowpass::Shadowpass(const uint32_t resolution) :
    map(std::make_unique<ShadowMap>(resolution)) {}

void Shadowpass::rebuild(const uint32_t resolution) {
    map = std::make_unique<ShadowMap>(resolution);
    cached.fill(false);
}

void Shadowpass::render(const thread::MazeRenderFrame& frame,
                        std::optional<GpuTimer>&       timer) {
    drawCascades(frame, timer);
    drawCubes(frame, timer);
}

void Shadowpass::bind(const Shader&                  shader,
                      const thread::MazeRenderFrame& frame) const {
    shader.setMat4Array(
        "lightSpaceMatrices",
        std::span(frame.lightSpaceMatrices).first(frame.cascadeCount));
    shader.setInteger("cascadeCount", static_cast<int>(frame.cascadeCount));
    if (frame.settings.directional.enabled &&
        frame.settings.directional.castShadow) {
        map->bindTexture(1);
    }
}

void Shadowpass::bindPoint(const Shader&                  shader,
                           const thread::MazeRenderFrame& frame) const {
    shader.setInteger("pointShadowCount", static_cast<int>(pointCount(frame)));
    pointMap->bindTexture(13);
}

uint32_t Shadowpass::pointCount(const thread::MazeRenderFrame& frame) const {
    if (pointOff) {
        return 0;
    }
    return std::min(static_cast<uint32_t>(frame.settings.numLights),
                    PointShadowMap::maxLights);
}

// Each cascade is drawn again only when its own matrix changed, so a camera
// that only turns redraws nothing.
void Shadowpass::drawCascades(const thread::MazeRenderFrame& frame,
                              std::optional<GpuTimer>&       timer) {
    if (!frame.settings.directional.enabled ||
        !frame.settings.directional.castShadow) {
        return;
    }
    for (uint32_t c = 0; c < frame.cascadeCount; c++) {
        if (cacheOff || !cached[c] ||
            frame.lightSpaceMatrices[c] != cachedMatrices[c] ||
            frame.shadowCuts[c] != cachedCuts[c]) {
            gpuBegin(timer, "shadow");
            drawCascade(frame, c, timer);
            gpuEnd(timer);
            cachedMatrices[c] = frame.lightSpaceMatrices[c];
            cachedCuts[c]     = frame.shadowCuts[c];
            cached[c]         = true;
        }
    }
}

void Shadowpass::drawCubes(const thread::MazeRenderFrame& frame,
                           std::optional<GpuTimer>&       timer) {
    // One attenuation index for every light, so one range for every cube.
    const auto range =
        scene::Light::getAttenuationDistance(frame.settings.attenuationIndex);
    if (range != cachedRange) {
        pointCached.fill(false);
        cachedRange = range;
    }
    for (uint32_t l = 0; l < pointCount(frame); l++) {
        if (cacheOff || !pointCached[l] ||
            frame.lightPositions[l] != cachedPositions[l]) {
            gpuBegin(timer, "pointshadow");
            drawCube(frame, l, range);
            gpuEnd(timer);
            cachedPositions[l] = frame.lightPositions[l];
            pointCached[l]     = true;
        }
    }
}

void Shadowpass::drawCascade(const thread::MazeRenderFrame& frame,
                             const uint32_t                 cascade,
                             std::optional<GpuTimer>&       timer) const {
    SPONGE_PROFILE_SECTION("renderSceneToDepthMap");
    map->bind(cascade);

    const auto drawObjects = [&](const auto& shader, const AlphaPass pass) {
        shader->bind();
        shader->setMat4("lightSpaceMatrix", frame.lightSpaceMatrices[cascade]);
        for (size_t i = 0; i < frame.objectModels.size(); i++) {
            if (pass == AlphaPass::Masked &&
                !frame.objectModels[i]->hasMaskedMeshes()) {
                continue;
            }
            shader->setMat4("model", frame.objectModelMatrices[i]);
            const auto* cut = frame.shadowCuts[cascade].get();
            frame.objectModels[i]->render(
                shader, frame.objectMeshVisibleLight[cascade][i], pass,
                cut != nullptr ? std::span(cut->meshes[i]) :
                                 std::span<const sponge::scene::MeshCut>{},
                cut != nullptr ? std::span(cut->ranges) :
                                 std::span<const sponge::scene::IndexRange>{});
        }
        shader->unbind();
    };
    drawObjects(map->getShader(), AlphaPass::Opaque);
    drawObjects(map->getMaskedShader(), AlphaPass::Masked);

    // The blur runs inside unbind(); time it apart from the draw.
    gpuEnd(timer);
    gpuBegin(timer, "shadowblur");
    map->unbind(cascade);
}

void Shadowpass::cullFace(const thread::MazeRenderFrame& frame,
                          const glm::mat4&               viewProj) {
    const auto count = frame.objectModels.size();
    faceMeshVisible.resize(count);
    faceObjectVisible.assign(count, 1);
    if (!frame.objectMeshWorldBounds) {
        for (auto& mask : faceMeshVisible) {
            mask.clear();
        }
        return;
    }

    const sponge::scene::Frustum frustum(viewProj);
    for (size_t i = 0; i < count; i++) {
        const auto& boxes = (*frame.objectMeshWorldBounds)[i];
        auto&       mask  = faceMeshVisible[i];
        mask.resize(boxes.size());
        uint8_t any = 0;
        for (size_t m = 0; m < boxes.size(); m++) {
            mask[m] = frustum.intersects(boxes[m]) ? 1 : 0;
            any |= mask[m];
        }
        faceObjectVisible[i] = any;
    }
}

void Shadowpass::drawCube(const thread::MazeRenderFrame& frame,
                          const uint32_t light, const float range) {
    SPONGE_PROFILE_SECTION("renderPointLightToCube");
    const auto& position = frame.lightPositions[light];

    for (uint32_t face = 0; face < 6; face++) {
        pointMap->bind(light, face);
        const auto viewProj =
            PointShadowMap::faceViewProj(position, face, range);

        cullFace(frame, viewProj);

        // Every mesh in the face frustum, at LOD0: the cube does not depend
        // on the camera.
        const auto drawObjects = [&](const auto& shader, const AlphaPass pass) {
            shader->bind();
            shader->setMat4("viewProj", viewProj);
            shader->setFloat3("lightPos", position);
            shader->setFloat("lightRange", range);
            for (size_t i = 0; i < frame.objectModels.size(); i++) {
                if (faceObjectVisible[i] == 0 ||
                    (pass == AlphaPass::Masked &&
                     !frame.objectModels[i]->hasMaskedMeshes())) {
                    continue;
                }
                shader->setMat4("model", frame.objectModelMatrices[i]);
                frame.objectModels[i]->render(shader, faceMeshVisible[i], pass);
            }
            shader->unbind();
        };
        drawObjects(pointMap->getShader(), AlphaPass::Opaque);
        drawObjects(pointMap->getMaskedShader(), AlphaPass::Masked);
        pointMap->unbind();
    }
}
}  // namespace game::layer::passes
