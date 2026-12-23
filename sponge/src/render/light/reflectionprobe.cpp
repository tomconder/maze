#include "render/light/reflectionprobe.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"
#include "gpu/gl/gl.hpp"
#include "gpu/pass.hpp"
#include "logging/log.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <bit>

namespace sponge::render {
using gpu::AssetManager;

constexpr auto faceFormats =
    gpu::makeFormats({ gpu::ColorFormat::Rgba16F }, gpu::DepthFormat::D24);
constexpr auto prefilterFormats =
    gpu::makeFormats({ gpu::ColorFormat::Rgba16F }, gpu::DepthFormat::None);

namespace {
// The background when there is no environment image: a flat grey, in linear
// radiance. A tinted background would tint every shadow, so keep it grey.
constexpr std::array<float, 4> flatSky{ .6F, .6F, .6F, 1.F };

// Immutable storage for every face at every level.
uint32_t createCube(const int levels, const uint32_t size) {
    uint32_t id = 0;
    glCreateTextures(GL_TEXTURE_CUBE_MAP, 1, &id);
    // RGBA16F, not RGB16F: RGB16F is not a required color-renderable format
    // in GL 4.5 core, and both cubes are FBO attachments that
    // glGenerateTextureMipmap must be able to render into.
    glTextureStorage2D(id, levels, GL_RGBA16F, static_cast<GLsizei>(size),
                       static_cast<GLsizei>(size));
    glTextureParameteri(id, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTextureParameteri(id, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTextureParameteri(id, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTextureParameteri(id, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTextureParameteri(id, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    return id;
}
}  // namespace

ReflectionProbe::ReflectionProbe(const std::string& environmentPath) {
    // Filter across face edges, so rough mips show no seams.
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);

    // The capture keeps a full mip chain: the prefilter reads coarser levels
    // for wide lobes, which removes the noise of 512 samples.
    captureCube    = createCube(std::bit_width(faceSize), faceSize);
    resultCube     = createCube(mipLevels, faceSize);
    irradianceCube = createCube(1, irradianceSize);

    glCreateRenderbuffers(1, &depthRbo);
    glNamedRenderbufferStorage(depthRbo, GL_DEPTH_COMPONENT24,
                               static_cast<GLsizei>(faceSize),
                               static_cast<GLsizei>(faceSize));

    glCreateFramebuffers(1, &fbo);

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
            SPONGE_GL_WARN("Probe environment {} did not load; flat sky",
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

ReflectionProbe::~ReflectionProbe() {
    glDeleteFramebuffers(1, &fbo);
    glDeleteRenderbuffers(1, &depthRbo);
    glDeleteTextures(1, &captureCube);
    glDeleteTextures(1, &resultCube);
    glDeleteTextures(1, &irradianceCube);
}

void ReflectionProbe::beginFace(const int face) const {
    // A cube map face is layer `face` of the texture (GL 4.5).
    glNamedFramebufferTextureLayer(fbo, GL_COLOR_ATTACHMENT0, captureCube, 0,
                                   face);
    glNamedFramebufferRenderbuffer(fbo, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
                                   depthRbo);
    if (glCheckNamedFramebufferStatus(fbo, GL_FRAMEBUFFER) !=
        GL_FRAMEBUFFER_COMPLETE) {
        SPONGE_GL_CRITICAL("Reflection probe framebuffer is not complete!");
    }
    // Not glClear: the global clear colour is grey, and the sky is data.
    gpu::beginPass({ .target     = { fbo, faceFormats },
                     .width      = faceSize,
                     .height     = faceSize,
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
        glBindTextureUnit(0, 0);
    }
}

void ReflectionProbe::end() const {
    gpu::endPass();
}

void ReflectionProbe::prefilter() const {
    glGenerateTextureMipmap(captureCube);

    // Roughness 0 is a mirror: mip 0 is an exact copy of the capture.
    glCopyImageSubData(captureCube, GL_TEXTURE_CUBE_MAP, 0, 0, 0, 0, resultCube,
                       GL_TEXTURE_CUBE_MAP, 0, 0, 0, 0,
                       static_cast<GLsizei>(faceSize),
                       static_cast<GLsizei>(faceSize), 6);

    // Color only: detach the depth buffer, and do not test or blend.
    glNamedFramebufferRenderbuffer(fbo, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
                                   0);
    gpu::beginPass(
        { .target = { fbo, prefilterFormats },
          .width  = faceSize,
          .height = faceSize,
          .state  = gpu::PipelineState{ .depthTest = false, .blend = false } });

    shader->bind();
    glBindTextureUnit(0, captureCube);
    shader->setFloat("faceSize", static_cast<float>(faceSize));
    for (int level = 1; level < mipLevels; level++) {
        const auto size = static_cast<GLsizei>(faceSize >> level);
        gpu::setViewport(0, 0, size, size);
        shader->setFloat("roughness", static_cast<float>(level) /
                                          static_cast<float>(mipLevels - 1));
        for (int face = 0; face < 6; face++) {
            glNamedFramebufferTextureLayer(fbo, GL_COLOR_ATTACHMENT0,
                                           resultCube, level, face);
            if (level == 1 && face == 0 &&
                glCheckNamedFramebufferStatus(fbo, GL_FRAMEBUFFER) !=
                    GL_FRAMEBUFFER_COMPLETE) {
                SPONGE_GL_CRITICAL(
                    "Reflection probe prefilter framebuffer is not "
                    "complete!");
            }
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
        glNamedFramebufferTextureLayer(fbo, GL_COLOR_ATTACHMENT0,
                                       irradianceCube, 0, face);
        if (face == 0 && glCheckNamedFramebufferStatus(fbo, GL_FRAMEBUFFER) !=
                             GL_FRAMEBUFFER_COMPLETE) {
            SPONGE_GL_CRITICAL(
                "Reflection probe irradiance framebuffer is not complete!");
        }
        irradianceShader->setInteger("face", face);
        quad.draw();
    }
    irradianceShader->unbind();

    glBindTextureUnit(0, 0);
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
