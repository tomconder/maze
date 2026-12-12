#include "layer/passes/reflectionpass.hpp"

#include "debug/profiler.hpp"
#include "logging/log.hpp"
#include "platform/opengl/renderer/assetmanager.hpp"
#include "platform/opengl/renderer/rendererapi.hpp"
#include "platform/opengl/scene/mesh.hpp"

#include <glm/ext/matrix_clip_space.hpp>

#include <chrono>

namespace game::layer::passes {
using sponge::platform::opengl::renderer::AssetManager;
using sponge::platform::opengl::renderer::RendererAPI;
using sponge::platform::opengl::scene::AlphaPass;
using sponge::platform::opengl::scene::Mesh;
using sponge::platform::opengl::scene::PlanarReflection;
using sponge::platform::opengl::scene::ReflectionProbe;

Reflectionpass::Reflectionpass(const bool planar, const uint32_t width,
                               const uint32_t                          height,
                               const std::optional<scene::SceneProbe>& desc) {
    if (planar) {
        planarReflection = std::make_unique<PlanarReflection>(width, height);
        planarShader     = AssetManager::createShader({
            .name           = "planar",
            .vertexShader   = "planar.vert",
            .fragmentShader = "planar.frag",
        });
    }

    if (desc) {
        probeDesc = *desc;
        probe     = std::make_unique<ReflectionProbe>(desc->environment);
    }
}

void Reflectionpass::resize(const uint32_t width, const uint32_t height) {
    if (planarReflection) {
        planarReflection->resize(width, height);
    }
}

void Reflectionpass::bindProbe(const uint32_t unit) const {
    RendererAPI::bindTexture(unit, probe->getTexture());
}

void Reflectionpass::bindProbeIrradiance(const uint32_t unit) const {
    RendererAPI::bindTexture(unit, probe->getIrradiance());
}

void Reflectionpass::renderPlanar(const thread::MazeRenderFrame& frame,
                                  const Shadowpass& shadows) const {
    SPONGE_PROFILE_SECTION("renderPlanarReflection");
    planarReflection->begin();

    const auto shader = Mesh::getShader();
    shader->bind();
    // The clustered light grid and the SSAO texture are built for the game
    // camera, so the mirrored view uses neither.
    shader->setInteger("numLights", 0);
    shader->setBoolean("ssaoEnabled", false);
    shader->setBoolean("probeEnabled", false);
    shader->setFloat3("viewPos", frame.planarViewPos);
    shadows.bind(*shader, frame);

    for (size_t i = 0; i < frame.objectModels.size(); i++) {
        if (i == frame.planarIndex || frame.objectRefraction[i].refractive ||
            frame.planarObjectVisible[i] == 0) {
            continue;
        }
        const auto& modelMatrix = frame.objectModelMatrices[i];
        shader->setMat4("mvp", frame.planarViewProj * modelMatrix);
        shader->setMat4("model", modelMatrix);
        shader->setMat4(
            "normalMatrix",
            glm::mat4(glm::transpose(glm::inverse(glm::mat3(modelMatrix)))));
        shader->setFloat3("emissive", frame.objectEmissives[i]);
        frame.objectModels[i]->render(shader, AlphaPass::Solid);
    }

    shader->setInteger("numLights", frame.settings.numLights);
    shader->setBoolean("ssaoEnabled", frame.settings.ssaoEnabled);
    shader->unbind();

    planarReflection->end();
}

void Reflectionpass::captureProbe(const thread::MazeRenderFrame& frame,
                                  const Shadowpass&              shadows) {
    const auto  start      = std::chrono::steady_clock::now();
    const auto& desc       = probeDesc;
    const auto  projection = glm::perspective(glm::radians(90.F), 1.F,
                                              frame.nearPlane, frame.farPlane);

    const auto shader = Mesh::getShader();
    // Like the mirrored render: the light grid and SSAO belong to the game
    // camera. The probe must not sample itself while it is being drawn.
    shader->setInteger("numLights", 0);
    shader->setBoolean("ssaoEnabled", false);
    shader->setBoolean("probeEnabled", false);
    shader->setFloat3("viewPos", desc.position);
    shadows.bind(*shader, frame);

    for (int face = 0; face < 6; face++) {
        // beginFace() clears the face. On NVIDIA, a clear with this program
        // bound recompiles its vertex shader, so bind after the clear.
        probe->beginFace(face);
        shader->bind();
        const auto viewProj =
            projection * ReflectionProbe::faceView(desc.position, face);
        for (size_t i = 0; i < frame.objectModels.size(); i++) {
            if (frame.objectRefraction[i].refractive) {
                continue;
            }
            const auto& modelMatrix = frame.objectModelMatrices[i];
            shader->setMat4("mvp", viewProj * modelMatrix);
            shader->setMat4("model", modelMatrix);
            shader->setMat4("normalMatrix",
                            glm::mat4(glm::transpose(
                                glm::inverse(glm::mat3(modelMatrix)))));
            shader->setFloat3("emissive", frame.objectEmissives[i]);
            frame.objectModels[i]->render(shader, AlphaPass::Solid);
        }
        shader->unbind();
        probe->end();
    }

    shader->setInteger("numLights", frame.settings.numLights);
    shader->setBoolean("ssaoEnabled", frame.settings.ssaoEnabled);

    probe->prefilter();

    shader->setFloat3("probePosition", desc.position);
    shader->setFloat3("probeBoxMin", desc.boxMin);
    shader->setFloat3("probeBoxMax", desc.boxMax);
    shader->setFloat("probeMaxMip",
                     static_cast<float>(ReflectionProbe::mipLevels - 1));

    probeCaptured = true;

    // Unused when the log level compiles SPONGE_INFO out (release).
    [[maybe_unused]] const auto ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start)
            .count();
    SPONGE_INFO("Reflection probe captured in {:.1f} ms", ms);
}

void Reflectionpass::compositePlanar(const thread::MazeRenderFrame& frame,
                                     const int32_t                  screenWidth,
                                     const int32_t screenHeight) const {
    SPONGE_PROFILE_SECTION("renderPlanarComposite");
    const auto i = frame.planarIndex;
    // The global default, set here like Ssr does, so the blend does not
    // depend on the passes before it.
    RendererAPI::setAlphaBlend(true);

    const auto& modelMatrix = frame.objectModelMatrices[i];
    planarShader->bind();
    planarShader->setMat4("mvp", frame.cameraMVP * modelMatrix);
    planarShader->setMat4(
        "normalMatrix",
        glm::mat4(glm::transpose(glm::inverse(glm::mat3(modelMatrix)))));
    planarShader->setFloat3("planeNormal", frame.planarNormal);
    // The render thread's size, not the frame's: on a resize frame the
    // reflection image already has the new size.
    planarShader->setFloat2("screenSize",
                            glm::vec2(static_cast<float>(screenWidth),
                                      static_cast<float>(screenHeight)));
    planarShader->setFloat("strength", frame.objectReflectivity[i]);
    RendererAPI::bindTexture(11, planarReflection->getTexture());
    frame.objectModels[i]->render(planarShader, frame.objectMeshVisible[i],
                                  AlphaPass::All, frame.cameraCut.meshes[i],
                                  frame.cameraCut.ranges);
    planarShader->unbind();
}
}  // namespace game::layer::passes
