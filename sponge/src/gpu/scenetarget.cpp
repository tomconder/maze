#include "gpu/scenetarget.hpp"
#include "gpu/commands.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/gl.hpp"
#include "logging/log.hpp"

#include <array>
#include <cstdint>

namespace sponge::gpu {

SceneTarget::SceneTarget(const uint32_t width, const uint32_t height) :
    width(width), height(height) {
    shader = AssetManager::createShader(ShaderCreateInfo{
        .name           = shaderName.data(),
        .vertexShader   = "screenquad.vert",
        .fragmentShader = "tonemap.frag",
    });

    createFramebuffer();
}

SceneTarget::~SceneTarget() {
    destroyFramebuffer();
}

void SceneTarget::createFramebuffer() {
    // RGB16F, not RGB8: the whole point of this target is that radiance above
    // 1.0 survives as far as the bloom extract and the tone map.
    colorTexture = createRenderTarget(width, height, GL_RGB16F, GL_LINEAR);
    colorCopy    = createRenderTarget(width, height, GL_RGB16F, GL_LINEAR);

    // GL_DEPTH_COMPONENT24 to match the prepass FBO — blitDepthToCurrentFbo()
    // requires identical depth formats.
    depthRbo = createDepthRenderbuffer(width, height);
    fbo      = gpu::createFramebuffer("Scene", colorTexture, depthRbo);
}

void SceneTarget::destroyFramebuffer() {
    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &colorTexture);
    glDeleteTextures(1, &colorCopy);
    glDeleteRenderbuffers(1, &depthRbo);
}

void SceneTarget::begin() const {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
}

void SceneTarget::end() const {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

TextureHandle SceneTarget::copyColor() const {
    glCopyImageSubData(colorTexture, GL_TEXTURE_2D, 0, 0, 0, 0, colorCopy,
                       GL_TEXTURE_2D, 0, 0, 0, 0, static_cast<GLsizei>(width),
                       static_cast<GLsizei>(height), 1);
    return TextureHandle{ colorCopy };
}

void SceneTarget::resolve(const gpu::TextureHandle bloomTexId,
                          const float bloomIntensity, const bool ditherOutput,
                          const ToneMapper toneMapper) const {
    // Depth testing would discard the full-screen quad behind whatever the
    // scene pass left in the depth buffer.
    const StateScope scope;
    setDepthTest(false);

    shader->bind();
    shader->setFloat("bloomIntensity", bloomIntensity);
    shader->setBoolean("ditherOutput", ditherOutput);
    shader->setInteger("toneMapper", static_cast<int>(toneMapper));

    glBindTextureUnit(0, colorTexture);
    glBindTextureUnit(1, bloomTexId.id);

    quad.draw();

    shader->unbind();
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

}  // namespace sponge::gpu
