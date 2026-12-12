#include "layer/passes/prepass.hpp"

#include "debug/profiler.hpp"
#include "platform/opengl/renderer/assetmanager.hpp"
#include "platform/opengl/scene/mesh.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>

namespace game::layer::passes {
using sponge::platform::opengl::renderer::AssetManager;
using sponge::platform::opengl::scene::AlphaPass;
using sponge::platform::opengl::scene::Cube;
using sponge::platform::opengl::scene::DepthPrepass;
using sponge::platform::opengl::scene::OcclusionCuller;
using thread::AntiAliasing;

MazePrepass::MazePrepass(const uint32_t width, const uint32_t height,
                         const size_t objectCount) :
    cube(std::make_unique<Cube>()),
    occlusionCuller(std::make_unique<OcclusionCuller>(objectCount)),
    depth(std::make_unique<DepthPrepass>(width, height)) {
    depthPrepassShader = AssetManager::createShader({
        .name           = "depthprepass",
        .vertexShader   = "depthprepass.vert",
        .fragmentShader = "depthprepass.frag",
    });
    // Alpha-tested meshes: the discard stays out of the opaque program, which
    // keeps early-Z.
    depthPrepassMaskedShader = AssetManager::createShader({
        .name           = "depthprepass_masked",
        .vertexShader   = "depthprepass.vert",
        .fragmentShader = "depthprepass_masked.frag",
    });
    // Own vertex stage (instanced) and own program: the cube VAO enables only
    // position, the mesh VAOs enable four attributes, and NVIDIA recompiles
    // the vertex shader whenever one program sees both (API PERFORMANCE
    // 131218).
    depthPrepassCubeShader = AssetManager::createShader({
        .name           = "depthprepass_cube",
        .vertexShader   = "depthprepass_cube.vert",
        .fragmentShader = "depthprepass.frag",
    });
}

void MazePrepass::resize(const uint32_t width, const uint32_t height) {
    depth->resize(width, height);
}

void MazePrepass::pollOcclusion() {
    occlusionCuller->pollResults();
}

bool MazePrepass::visible(const size_t object) const {
    return occlusionCuller->isVisible(object);
}

size_t MazePrepass::draw(const thread::MazeRenderFrame& frame,
                         const float                    cubeScale) const {
    SPONGE_PROFILE_SECTION("renderDepthPrepass");
    // Only TAA reads the velocity target, so the other modes mask the writes
    // off. They still carry the plumbing: the RG16F attachment stays
    // allocated and the prepass shader still computes both clip-space
    // varyings. Cheap, but not free — measure before assuming parity with the
    // old depth-only pass.
    const bool writeVelocity = frame.settings.antiAliasing == AntiAliasing::Taa;

    depth->begin(writeVelocity);

    size_t     drawn       = 0;
    const auto drawObjects = [&](const auto& shader, const AlphaPass pass) {
        shader->bind();
        for (size_t i = 0; i < frame.objectModels.size(); ++i) {
            if (frame.objectRefraction[i].refractive) {
                continue;
            }
            if (pass == AlphaPass::Masked &&
                !frame.objectModels[i]->hasMaskedMeshes()) {
                continue;
            }
            if (!visible(i)) {
                continue;
            }

            // Rasterization uses the jittered matrix so prepass depth lines up
            // with the scene pass; motion is measured unjittered, or the
            // jitter itself would read as movement.
            const auto& modelMatrix = frame.objectModelMatrices[i];
            shader->setMat4("mvp", frame.cameraMVP * modelMatrix);
            shader->setMat4("normalMatrix",
                            glm::mat4(glm::transpose(glm::inverse(
                                glm::mat3(frame.cameraView * modelMatrix)))));
            shader->setMat4("mvpNoJitter", frame.cameraViewProj * modelMatrix);
            shader->setMat4("prevMvpNoJitter",
                            frame.prevCameraViewProj *
                                frame.prevObjectModelMatrices[i]);
            // The planar mirror has its own reflection; SSR must skip it.
            const bool planar = frame.planarActive && i == frame.planarIndex;
            shader->setFloat("reflectivity",
                             planar ? 0.F : frame.objectReflectivity[i]);
            drawn += frame.objectModels[i]->render(
                shader, frame.objectMeshVisible[i], pass,
                frame.cameraCut.meshes[i], frame.cameraCut.ranges);
        }
        shader->unbind();
    };
    drawObjects(depthPrepassShader, AlphaPass::Opaque);
    drawObjects(depthPrepassMaskedShader, AlphaPass::Masked);

    // Light cubes: one instanced draw. Including them here is what gives them
    // depth coverage and motion vectors. The instance buffer filled here is
    // also what renderLightCubes draws.
    if (frame.settings.numLights > 0) {
        std::array<Cube::Instance, Cube::maxInstances> instances;
        const auto                                     count =
            std::min(frame.settings.numLights, Cube::maxInstances);
        for (int32_t i = 0; i < count; i++) {
            instances[i] = { .position =
                                 glm::vec4(frame.lightPositions[i], 1.F),
                             .prevPosition =
                                 glm::vec4(frame.prevLightPositions[i], 1.F),
                             .color = glm::vec4(frame.lightColors[i], 1.F) };
        }
        cube->setInstances({ instances.data(), static_cast<size_t>(count) });

        depthPrepassCubeShader->bind();
        depthPrepassCubeShader->setFloat("reflectivity", 0.F);
        depthPrepassCubeShader->setFloat("cubeScale", cubeScale);
        depthPrepassCubeShader->setMat4("mvp", frame.cameraMVP);
        depthPrepassCubeShader->setMat4("mvpNoJitter", frame.cameraViewProj);
        depthPrepassCubeShader->setMat4("prevMvpNoJitter",
                                        frame.prevCameraViewProj);
        cube->renderInstanced(count);
    }

    depthPrepassCubeShader->unbind();

    depth->end();
    return drawn;
}

void MazePrepass::queryOcclusion(
    const thread::MazeRenderFrame&          frame,
    const std::vector<sponge::scene::AABB>& bounds) const {
    SPONGE_PROFILE_SECTION("renderOcclusionQueries");
    // Test every object's AABB against the depth prepass just rasterized.
    // The query writes no depth, so it can't perturb the buffer the opaque
    // pass is about to blit and depth-test against.
    depth->bind();
    occlusionCuller->query(bounds, frame.cameraMVP, frame.cameraPos);
    depth->unbind();
}

void MazePrepass::drawLightCubes(const thread::MazeRenderFrame& frame,
                                 const float cubeScale) const {
    SPONGE_PROFILE_SECTION("renderLightCubes");
    if (frame.settings.numLights == 0) {
        return;
    }

    const auto shader = cube->getShader();
    shader->bind();

    shader->setFloat("cubeScale", cubeScale);
    shader->setMat4("mvp", frame.cameraMVP);
    cube->renderInstanced(frame.settings.numLights);

    shader->unbind();
}
}  // namespace game::layer::passes
