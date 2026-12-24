#include "gpu/cubemap.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/gl/gl.hpp"

namespace sponge::gpu {

CubeMap::CubeMap(const uint32_t size, const uint32_t levels) : size(size) {
    // Filter across face edges, so rough mips show no seams.
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);

    glCreateTextures(GL_TEXTURE_CUBE_MAP, 1, &id);
    // RGBA16F, not RGB16F: RGB16F is not a required color-renderable format
    // in GL 4.5 core, and a cube is a framebuffer attachment that
    // glGenerateTextureMipmap must be able to render into.
    glTextureStorage2D(id, static_cast<GLsizei>(levels), GL_RGBA16F,
                       static_cast<GLsizei>(size), static_cast<GLsizei>(size));
    glTextureParameteri(id, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTextureParameteri(id, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTextureParameteri(id, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTextureParameteri(id, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTextureParameteri(id, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
}

CubeMap::~CubeMap() {
    destroyLater(ObjectKind::Texture, id);
}

void CubeMap::generateMipmaps() const {
    glGenerateTextureMipmap(id);
}

void CubeMap::copyLevel0From(const CubeMap& source) const {
    glCopyImageSubData(source.id, GL_TEXTURE_CUBE_MAP, 0, 0, 0, 0, id,
                       GL_TEXTURE_CUBE_MAP, 0, 0, 0, 0,
                       static_cast<GLsizei>(size), static_cast<GLsizei>(size),
                       faceCount);
}

CubeFaceTarget::CubeFaceTarget(const uint32_t size, const DepthFormat depth) :
    formats(makeFormats({ ColorFormat::Rgba16F }, depth)) {
    glCreateFramebuffers(1, &fbo);
    if (depth == DepthFormat::None) {
        return;
    }
    depthRbo = createDepthRenderbuffer(size, size);
    glNamedFramebufferRenderbuffer(fbo, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
                                   depthRbo);
}

CubeFaceTarget::~CubeFaceTarget() {
    destroyLater(ObjectKind::Framebuffer, fbo);
    destroyLater(ObjectKind::Renderbuffer, depthRbo);
}

FramebufferHandle CubeFaceTarget::attach(const CubeMap& cube,
                                         const uint32_t level,
                                         const uint32_t face) const {
    // A cube map face is layer `face` of the texture (GL 4.5).
    glNamedFramebufferTextureLayer(fbo, GL_COLOR_ATTACHMENT0, cube.handle().id,
                                   static_cast<GLint>(level),
                                   static_cast<GLint>(face));
    if (glCheckNamedFramebufferStatus(fbo, GL_FRAMEBUFFER) !=
        GL_FRAMEBUFFER_COMPLETE) {
        SPONGE_GL_CRITICAL("Cube face framebuffer is not complete!");
    }
    return { fbo, formats };
}

}  // namespace sponge::gpu
