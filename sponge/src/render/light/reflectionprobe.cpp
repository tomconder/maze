#include "render/light/reflectionprobe.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"
#include "gpu/pass.hpp"
#include "logging/log.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <bit>

namespace sponge::render {
using gpu::AssetManager;

namespace {
// The background when there is no environment image: a flat grey, in linear
// radiance. A tinted background would tint every shadow, so keep it grey.
constexpr std::array<float, 4> flatSky{ .6F, .6F, .6F, 1.F };
}  // namespace

ReflectionProbe::ReflectionProbe(const std::string& environmentPath) :
    // The capture keeps a full mip chain: the prefilter reads coarser levels
    // for wide lobes, which removes the noise of 512 samples.
    captureCube(faceSize, static_cast<uint32_t>(std::bit_width(faceSize))),
    resultCube(faceSize, static_cast<uint32_t>(mipLevels)),
    irradianceCube(irradianceSize, 1),
    faceTarget(faceSize, gpu::DepthFormat::D24),
    colorTarget(faceSize, gpu::DepthFormat::None) {
    shader           = AssetManager::createShader(gpu::ShaderCreateInfo{
        .name           = "probe_prefilter",
        .vertexShader   = "screenquad.vert",
        .fragmentShader = "probe_prefilter.frag",
    });
    irradianceShader = AssetManager::createShader(gpu::ShaderCreateInfo{
        .name           = "probe_irradiance",
        .vertexShader   = "screenquad.vert",
        .fragmentShader = "probe_irradiance.frag",
    });

    if (!environmentPath.empty()) {
        environment = AssetManager::createTexture(gpu::TextureCreateInfo{
            .name = "probe_environment",
            .path = environmentPath,
        });
        // A file that fails to load leaves a texture with no storage, which
        // samples as black. Fall back to the flat grey instead.
        if (environment->getWidth() == 0) {
            SPONGE_GPU_WARN("Probe environment {} did not load; flat sky",
                            environmentPath);
            environment.reset();
        }
    }
    if (environment) {
        skyShader = AssetManager::createShader(gpu::ShaderCreateInfo{
            .name           = "probe_sky",
            .vertexShader   = "screenquad.vert",
            .fragmentShader = "probe_sky.frag",
        });
    }
}

ReflectionProbe::~ReflectionProbe() = default;

void ReflectionProbe::beginFace(const int face) const {
    // Not a clear call: the global clear colour is grey, and the sky is data.
    gpu::beginPass({ .target = faceTarget.attach(captureCube, 0,
                                                 static_cast<uint32_t>(face)),
                     .width  = faceSize,
                     .height = faceSize,
                     .clearColor = flatSky,
                     .clearDepth = 1.F,
                     .state      = gpu::PipelineState{} });

    if (environment) {
        // After the clears: a clear with a program bound recompiles it on
        // NVIDIA. The image goes in behind the scene, with no depth test, so
        // it neither writes depth nor hides anything drawn after it.
        const gpu::StateScope scope;
        gpu::apply({ .depthTest = false, .blend = false });
        skyShader->bind();
        environment->bind(0);
        skyShader->setInteger("face", face);
        quad.draw();
        skyShader->unbind();
        gpu::bindTexture(0, {});
    }
}

void ReflectionProbe::end() const {
    gpu::endPass();
}

void ReflectionProbe::prefilter() const {
    captureCube.generateMipmaps();

    // Roughness 0 is a mirror: mip 0 is an exact copy of the capture.
    resultCube.copyLevel0From(captureCube);

    // Color only: no depth buffer, and do not test or blend.
    gpu::beginPass(
        { .target = colorTarget.attach(resultCube, 1, 0),
          .width  = faceSize,
          .height = faceSize,
          .state  = gpu::PipelineState{ .depthTest = false, .blend = false } });

    shader->bind();
    gpu::bindTexture(0, captureCube.handle());
    shader->setFloat("faceSize", static_cast<float>(faceSize));
    for (int level = 1; level < mipLevels; level++) {
        const auto size = static_cast<int32_t>(faceSize >> level);
        gpu::setViewport(0, 0, size, size);
        shader->setFloat("roughness", static_cast<float>(level) /
                                          static_cast<float>(mipLevels - 1));
        for (int face = 0; face < 6; face++) {
            colorTarget.attach(resultCube, static_cast<uint32_t>(level),
                               static_cast<uint32_t>(face));
            shader->setInteger("face", face);
            quad.draw();
        }
    }
    shader->unbind();

    // The capture's mip chain is still bound on unit 0 for the cosine lobe.
    irradianceShader->bind();
    irradianceShader->setFloat("faceSize", static_cast<float>(faceSize));
    gpu::setViewport(0, 0, static_cast<int32_t>(irradianceSize),
                     static_cast<int32_t>(irradianceSize));
    for (int face = 0; face < 6; face++) {
        colorTarget.attach(irradianceCube, 0, static_cast<uint32_t>(face));
        irradianceShader->setInteger("face", face);
        quad.draw();
    }
    irradianceShader->unbind();

    gpu::bindTexture(0, {});
    end();
}

glm::mat4 ReflectionProbe::faceView(const glm::vec3& position, const int face) {
    static constexpr std::array<glm::vec3, 6> forward{
        glm::vec3(1.F, 0.F, 0.F), glm::vec3(-1.F, 0.F, 0.F),
        glm::vec3(0.F, 1.F, 0.F), glm::vec3(0.F, -1.F, 0.F),
        glm::vec3(0.F, 0.F, 1.F), glm::vec3(0.F, 0.F, -1.F),
    };
    static constexpr std::array<glm::vec3, 6> up{
        glm::vec3(0.F, -1.F, 0.F), glm::vec3(0.F, -1.F, 0.F),
        glm::vec3(0.F, 0.F, 1.F),  glm::vec3(0.F, 0.F, -1.F),
        glm::vec3(0.F, -1.F, 0.F), glm::vec3(0.F, -1.F, 0.F),
    };
    return glm::lookAt(position, position + forward[face], up[face]);
}

}  // namespace sponge::render
