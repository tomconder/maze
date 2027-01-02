#include "layer/passes/prepass.hpp"

#include "debug/profiler.hpp"
#include "gpu/assetmanager.hpp"
#include "render/mesh/mesh.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <fstream>

namespace game::layer::passes {
using sponge::gpu::AssetManager;
using sponge::render::AlphaPass;
using sponge::render::Cube;
using sponge::render::DepthPrepass;
using sponge::render::HiZCuller;
using sponge::render::OcclusionCuller;
using sponge::render::VelocityWrite;
using thread::AntiAliasing;

namespace {
enum class ObjectMotion : uint8_t { Static, Moving };
}  // namespace

Prepass::Prepass(const uint32_t width, const uint32_t height,
                 const size_t objectCount) :
    cube(std::make_unique<Cube>()),
    occlusionCuller(std::make_unique<OcclusionCuller>(objectCount)),
    depth(std::make_unique<DepthPrepass>(width, height)),
    width(width),
    height(height),
    objectCount(objectCount) {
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
    opaqueUniforms           = findObjectUniforms(*depthPrepassShader);
    maskedUniforms           = findObjectUniforms(*depthPrepassMaskedShader);
    // Own vertex stage (instanced) and own program: the cube VAO enables only
    // position, the mesh VAOs enable four attributes, and NVIDIA recompiles
    // the vertex shader whenever one program sees both (API PERFORMANCE
    // 131218).
    depthPrepassCubeShader = AssetManager::createShader({
        .name           = "depthprepass_cube",
        .vertexShader   = "depthprepass_cube.vert",
        .fragmentShader = "depthprepass.frag",
    });
    setOcclusionMode(OcclusionMode::HiZ);
}

Prepass::ObjectUniforms
    Prepass::findObjectUniforms(const sponge::gpu::Shader& shader) {
    return {
        .mvp                    = shader.findUniform("mvp"),
        .normalMatrix           = shader.findUniform("normalMatrix"),
        .mvpNoJitter            = shader.findUniform("mvpNoJitter"),
        .prevMvpNoJitter        = shader.findUniform("prevMvpNoJitter"),
        .reflectivity           = shader.findUniform("reflectivity"),
        .previousInstanceOffset = shader.findUniform("previousInstanceOffset"),
    };
}

Prepass::~Prepass() = default;

void Prepass::setOcclusionMode(const OcclusionMode newMode) {
    mode = newMode;
    if (mode != OcclusionMode::Queries && !hizCuller) {
        hizCuller = std::make_unique<HiZCuller>(width, height, objectCount);
    }
}

void Prepass::resize(const uint32_t newWidth, const uint32_t newHeight) {
    width  = newWidth;
    height = newHeight;
    depth->resize(width, height);
    if (hizCuller) {
        hizCuller->resize(width, height);
    }
}

void Prepass::pollOcclusion() {
    if (mode != OcclusionMode::HiZ) {
        occlusionCuller->pollResults();
    }
    if (mode == OcclusionMode::Queries) {
        return;
    }
    hizCuller->pollResults();
    if (mode != OcclusionMode::Compare) {
        return;
    }

    // An object stays visible until its first query answer, so the first
    // frames would count Hi-Z answers as extra.
    constexpr uint64_t warmupFrames = 60;
    if (++compareTotals.frames <= warmupFrames) {
        return;
    }
    for (size_t i = 0; i < objectCount; i++) {
        const bool queryHides = !occlusionCuller->isVisible(i);
        const bool hizHides   = !hizCuller->isVisible(i);
        compareTotals.queryHidden += queryHides ? 1 : 0;
        compareTotals.hizHidden += hizHides ? 1 : 0;
        compareTotals.hizOnlyHidden += hizHides && !queryHides ? 1 : 0;
        compareTotals.queryOnlyHidden += queryHides && !hizHides ? 1 : 0;
    }

    constexpr uint64_t reportEvery = 60;
    if (compareTotals.frames % reportEvery == 0) {
        writeCompareReport();
    }
}

void Prepass::writeCompareReport() const {
    // A file, not the log: release builds compile SPONGE_INFO out.
    std::ofstream out("capture_occlusion.txt");
    out << std::format(
        "frames={} queryHidden={} hizHidden={} hizHidOnly={} queryHidOnly={}\n",
        compareTotals.frames, compareTotals.queryHidden,
        compareTotals.hizHidden, compareTotals.hizOnlyHidden,
        compareTotals.queryOnlyHidden);
}

bool Prepass::visible(const size_t object) const {
    if (mode == OcclusionMode::HiZ) {
        return hizCuller->isVisible(object);
    }
    return occlusionCuller->isVisible(object);
}

size_t Prepass::draw(const thread::MazeRenderFrame& frame,
                     const float                    cubeScale) const {
    SPONGE_PROFILE_SECTION("renderDepthPrepass");
    // Only TAA reads the velocity target, so the other modes never write it.
    // They still carry the plumbing: the RG16F attachment stays allocated and
    // the prepass shader still computes both clip-space varyings.
    //
    // TAA writes velocity only for objects that moved, drawn after the rest;
    // everything else reads as camera motion, which the resolve rebuilds from
    // depth. Writing it for every object cost about 0.5 ms at 4K.
    const auto writeVelocity =
        frame.settings.antiAliasing == AntiAliasing::Taa ? VelocityWrite::On :
                                                           VelocityWrite::Off;

    depth->begin(writeVelocity);

    const auto moved = [&frame](const size_t i) {
        return frame.objectModelMatrices[i] !=
                   frame.prevObjectModelMatrices[i] ||
               frame.objectModels[i]->moved();
    };

    size_t     drawn       = 0;
    const auto drawObjects = [&](const auto&           shader,
                                 const ObjectUniforms& uniforms,
                                 const AlphaPass       pass,
                                 const ObjectMotion    motion) {
        shader->bind();
        for (size_t i = 0; i < frame.objectModels.size(); ++i) {
            if (pass == AlphaPass::Masked &&
                !frame.objectModels[i]->hasMaskedMeshes()) {
                continue;
            }
            if (!visible(i)) {
                continue;
            }
            if (moved(i) != (motion == ObjectMotion::Moving)) {
                continue;
            }

            // Rasterization uses the jittered matrix so prepass depth lines up
            // with the scene pass; motion is measured unjittered, or the
            // jitter itself would read as movement.
            const auto& modelMatrix = frame.objectModelMatrices[i];
            shader->setMat4(uniforms.mvp, frame.cameraMVP * modelMatrix);
            shader->setMat4(uniforms.normalMatrix,
                            glm::mat4(glm::transpose(glm::inverse(
                                glm::mat3(frame.cameraView * modelMatrix)))));
            shader->setMat4(uniforms.mvpNoJitter,
                            frame.cameraViewProj * modelMatrix);
            shader->setMat4(uniforms.prevMvpNoJitter,
                            frame.prevCameraViewProj *
                                frame.prevObjectModelMatrices[i]);
            // The planar mirror has its own reflection; SSR must skip it.
            const bool planar = frame.planarActive && i == frame.planarIndex;
            shader->setFloat(uniforms.reflectivity,
                             planar ? 0.F : frame.objectReflectivity[i]);
            shader->setInteger(
                uniforms.previousInstanceOffset,
                static_cast<int>(frame.objectModels[i]->previousOffset()));
            drawn += frame.objectModels[i]->render(
                shader, frame.objectMeshVisible[i], pass,
                frame.cameraCut.meshes[i], frame.cameraCut.ranges);
        }
        shader->unbind();
    };
    drawObjects(depthPrepassShader, opaqueUniforms, AlphaPass::Opaque,
                ObjectMotion::Static);
    drawObjects(depthPrepassMaskedShader, maskedUniforms, AlphaPass::Masked,
                ObjectMotion::Static);

    depth->setVelocityWrite(writeVelocity);
    drawObjects(depthPrepassShader, opaqueUniforms, AlphaPass::Opaque,
                ObjectMotion::Moving);
    drawObjects(depthPrepassMaskedShader, maskedUniforms, AlphaPass::Masked,
                ObjectMotion::Moving);

    // Light cubes: one instanced draw. Including them here is what gives them
    // depth coverage and motion vectors. The instance buffer filled here is
    // also what renderLightCubes draws.
    if (frame.settings.numLights > 0) {
        std::array<Cube::Instance, Cube::maxInstances> instances;
        const auto                                     count =
            std::min(frame.settings.numLights, Cube::maxInstances);
        for (int32_t i = 0; i < count; i++) {
            instances[i] = { .position =
                                 glm::vec4(frame.lights[i].position, 1.F),
                             .prevPosition =
                                 glm::vec4(frame.prevLightPositions[i], 1.F),
                             .color = glm::vec4(frame.lights[i].color, 1.F) };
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

void Prepass::queryOcclusion(
    const thread::MazeRenderFrame&         frame,
    const std::vector<sponge::math::AABB>& bounds) const {
    SPONGE_PROFILE_SECTION("renderOcclusionQueries");
    if (mode != OcclusionMode::Queries) {
        hizCuller->cull(depth->getDepthTexture(), bounds, frame.cameraMVP,
                        frame.cameraPos);
    }
    if (mode == OcclusionMode::HiZ) {
        return;
    }
    // Test every object's AABB against the depth prepass just rasterized.
    // The query writes no depth, so it can't perturb the buffer the opaque
    // pass is about to blit and depth-test against.
    depth->bind();
    occlusionCuller->query(bounds, frame.cameraMVP, frame.cameraPos);
    depth->unbind();
}

void Prepass::drawLightCubes(const thread::MazeRenderFrame& frame,
                             const float                    cubeScale) const {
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
