#include "platform/opengl/scene/scenetarget.hpp"

#include "logging/log.hpp"
#include "platform/opengl/renderer/assetmanager.hpp"
#include "platform/opengl/renderer/gl.hpp"

#include <array>
#include <cstdint>

namespace sponge::platform::opengl::scene {
using renderer::AssetManager;

SceneTarget::SceneTarget(const uint32_t width, const uint32_t height) :
    width(width), height(height) {
    initialize();
}

SceneTarget::~SceneTarget() {
    destroyFramebuffer();
}

void SceneTarget::initialize() {
    shader = AssetManager::createShader(renderer::ShaderCreateInfo{
        .name           = shaderName.data(),
        .vertexShader   = "screenquad.vert",
        .fragmentShader = "tonemap.frag",
    });

    createFramebuffer();
}

void SceneTarget::createFramebuffer() {
    // RGB16F, not RGB8: the whole point of this target is that radiance above
    // 1.0 survives as far as the bloom extract and the tone map.
    colorTexture =
        renderer::createRenderTarget(width, height, GL_RGB16F, GL_LINEAR);
    colorCopy =
        renderer::createRenderTarget(width, height, GL_RGB16F, GL_LINEAR);

    // GL_DEPTH_COMPONENT24 to match the prepass FBO — blitDepthToCurrentFbo()
    // requires identical depth formats.
    depthRbo = renderer::createDepthRenderbuffer(width, height);
    fbo      = renderer::createFramebuffer("Scene", colorTexture, depthRbo);
}

void SceneTarget::destroyFramebuffer() {
    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &colorTexture);
    glDeleteTextures(1, &colorCopy);
    glDeleteRenderbuffers(1, &depthRbo);
    fbo = colorTexture = colorCopy = depthRbo = 0;
}

void SceneTarget::begin() const {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
}

void SceneTarget::end() const {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

uint32_t SceneTarget::copyColor() const {
    glCopyImageSubData(colorTexture, GL_TEXTURE_2D, 0, 0, 0, 0, colorCopy,
                       GL_TEXTURE_2D, 0, 0, 0, 0, static_cast<GLsizei>(width),
                       static_cast<GLsizei>(height), 1);
    return colorCopy;
}

void SceneTarget::resolve(const uint32_t bloomTexId, const float bloomIntensity,
                          const bool       ditherOutput,
                          const ToneMapper toneMapper) const {
    // Depth testing would discard the full-screen quad behind whatever the
    // scene pass left in the depth buffer.
    glDisable(GL_DEPTH_TEST);

    shader->bind();
    shader->setFloat("bloomIntensity", bloomIntensity);
    shader->setBoolean("ditherOutput", ditherOutput);
    shader->setInteger("toneMapper", static_cast<int>(toneMapper));

    glBindTextureUnit(0, colorTexture);
    glBindTextureUnit(1, bloomTexId);

    quad.draw();

    shader->unbind();

    glEnable(GL_DEPTH_TEST);
}

void SceneTarget::resize(const uint32_t newWidth, const uint32_t newHeight) {
    if (width == newWidth && height == newHeight) {
        return;
    }
    width  = newWidth;
    height = newHeight;
    destroyFramebuffer();
    createFramebuffer();
}

}  // namespace sponge::platform::opengl::scene
