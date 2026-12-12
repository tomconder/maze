#include "layer/passes/shadows.hpp"

#include "debug/profiler.hpp"
#include "layer/passes/gpupass.hpp"
#include "platform/opengl/scene/mesh.hpp"
#include "scene/light.hpp"

#include <algorithm>
#include <span>

namespace game::layer::passes {
using sponge::platform::opengl::debug::GpuTimer;
using sponge::platform::opengl::renderer::Shader;
using sponge::platform::opengl::scene::AlphaPass;
using sponge::platform::opengl::scene::PointShadowMap;
using sponge::platform::opengl::scene::ShadowMap;

MazeShadows::MazeShadows(const uint32_t resolution) :
    map(std::make_unique<ShadowMap>(resolution)) {}

void MazeShadows::rebuild(const uint32_t resolution) {
    map = std::make_unique<ShadowMap>(resolution);
    cached.fill(false);
}

void MazeShadows::render(const thread::MazeRenderFrame& frame,
                         std::optional<GpuTimer>&       timer) {
    drawCascades(frame, timer);
    drawCubes(frame, timer);
}

void MazeShadows::bind(const Shader&                  shader,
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

void MazeShadows::bindPoint(const Shader&                  shader,
                            const thread::MazeRenderFrame& frame) const {
    shader.setInteger("pointShadowCount", static_cast<int>(pointCount(frame)));
    pointMap->bindTexture(13);
}

uint32_t MazeShadows::pointCount(const thread::MazeRenderFrame& frame) const {
    if (pointOff) {
        return 0;
    }
    return std::min(static_cast<uint32_t>(frame.settings.numLights),
                    PointShadowMap::maxLights);
}

// Each cascade is drawn again only when its own matrix changed, so a camera
// that only turns redraws nothing.
void MazeShadows::drawCascades(const thread::MazeRenderFrame& frame,
                               std::optional<GpuTimer>&       timer) {
    if (!frame.settings.directional.enabled ||
        !frame.settings.directional.castShadow) {
        return;
    }
    if (frame.refractionEnabled != cachedRefraction) {
        // every cascade, including ones not drawn this frame
        cached.fill(false);
        cachedRefraction = frame.refractionEnabled;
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

void MazeShadows::drawCubes(const thread::MazeRenderFrame& frame,
                            std::optional<GpuTimer>&       timer) {
    // One attenuation index for every light, so one range for every cube.
    const auto range =
        scene::Light::getAttenuationDistance(frame.settings.attenuationIndex);
    if (range != cachedRange ||
        frame.refractionEnabled != pointCachedRefraction) {
        // glass casts a shadow only while refraction is off
        pointCached.fill(false);
        cachedRange           = range;
        pointCachedRefraction = frame.refractionEnabled;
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

void MazeShadows::drawCascade(const thread::MazeRenderFrame& frame,
                              const uint32_t                 cascade,
                              std::optional<GpuTimer>&       timer) const {
    SPONGE_PROFILE_SECTION("renderSceneToDepthMap");
    map->bind(cascade);

    const auto drawObjects = [&](const auto& shader, const AlphaPass pass) {
        shader->bind();
        shader->setMat4("lightSpaceMatrix", frame.lightSpaceMatrices[cascade]);
        for (size_t i = 0; i < frame.objectModels.size(); i++) {
            if (frame.objectRefraction[i].refractive ||
                (pass == AlphaPass::Masked &&
                 !frame.objectModels[i]->hasMaskedMeshes())) {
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

void MazeShadows::drawCube(const thread::MazeRenderFrame& frame,
                           const uint32_t light, const float range) const {
    SPONGE_PROFILE_SECTION("renderPointLightToCube");
    const auto& position = frame.lightPositions[light];

    for (uint32_t face = 0; face < 6; face++) {
        pointMap->bind(light, face);
        const auto viewProj =
            PointShadowMap::faceViewProj(position, face, range);

        // Every mesh, at LOD0: the cube does not depend on the camera.
        const auto drawObjects = [&](const auto& shader, const AlphaPass pass) {
            shader->bind();
            shader->setMat4("viewProj", viewProj);
            shader->setFloat3("lightPos", position);
            shader->setFloat("lightRange", range);
            for (size_t i = 0; i < frame.objectModels.size(); i++) {
                if (frame.objectRefraction[i].refractive ||
                    (pass == AlphaPass::Masked &&
                     !frame.objectModels[i]->hasMaskedMeshes())) {
                    continue;
                }
                shader->setMat4("model", frame.objectModelMatrices[i]);
                frame.objectModels[i]->render(shader, pass);
            }
            shader->unbind();
        };
        drawObjects(pointMap->getShader(), AlphaPass::Opaque);
        drawObjects(pointMap->getMaskedShader(), AlphaPass::Masked);
        pointMap->unbind();
    }
}
}  // namespace game::layer::passes
