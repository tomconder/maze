#include "gpu/layertarget.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/gl/gl.hpp"

namespace sponge::gpu {

LayerTarget::LayerTarget(const LayerTargetInfo& info) :
    formats(makeFormats({ info.format }, DepthFormat::D24)) {
    const bool cube = info.kind == LayerKind::CubeArray;
    if (cube) {
        // The lookup filters across face edges, so a lit surface near an edge
        // of a cube reads no seam.
        glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
    }

    glCreateTextures(cube ? GL_TEXTURE_CUBE_MAP_ARRAY : GL_TEXTURE_2D_ARRAY, 1,
                     &id);
    glTextureStorage3D(
        id, 1, internalFormat(info.format), static_cast<GLsizei>(info.width),
        static_cast<GLsizei>(info.height), static_cast<GLsizei>(info.layers));

    // A view does not inherit the parent's sampler state, so the array and
    // each view get the same one.
    const auto setSampler = [&info](const uint32_t texture) {
        const GLint filter =
            info.filter == LayerFilter::Linear ? GL_LINEAR : GL_NEAREST;
        const GLint wrap = info.border ? GL_CLAMP_TO_BORDER : GL_CLAMP_TO_EDGE;
        glTextureParameteri(texture, GL_TEXTURE_MIN_FILTER, filter);
        glTextureParameteri(texture, GL_TEXTURE_MAG_FILTER, filter);
        glTextureParameteri(texture, GL_TEXTURE_WRAP_S, wrap);
        glTextureParameteri(texture, GL_TEXTURE_WRAP_T, wrap);
        glTextureParameteri(texture, GL_TEXTURE_WRAP_R, wrap);
        if (info.border) {
            glTextureParameterfv(texture, GL_TEXTURE_BORDER_COLOR,
                                 info.border->data());
        }
    };
    setSampler(id);

    if (!cube) {
        // glTextureView needs a name that has no target yet, so these come
        // from glGenTextures; glCreateTextures would fix the target to 2D too
        // soon.
        views.resize(info.layers);
        glGenTextures(static_cast<GLsizei>(info.layers), views.data());
        for (uint32_t layer = 0; layer < info.layers; layer++) {
            glTextureView(views[layer], GL_TEXTURE_2D, id,
                          internalFormat(info.format), 0, 1, layer, 1);
            setSampler(views[layer]);
        }
    }

    depthRbo = createDepthRenderbuffer(info.width, info.height);
    glCreateFramebuffers(1, &fbo);
    glNamedFramebufferRenderbuffer(fbo, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
                                   depthRbo);
    labelObject(GL_FRAMEBUFFER, fbo, info.name + " FBO");
    labelObject(GL_TEXTURE, id, info.name);
}

LayerTarget::~LayerTarget() {
    destroyLater(ObjectKind::Framebuffer, fbo);
    destroyLater(ObjectKind::Renderbuffer, depthRbo);
    destroyLater(ObjectKind::Texture, id);
    destroyLater(ObjectKind::Texture, views);
}

FramebufferHandle LayerTarget::attach(const uint32_t layer) const {
    glNamedFramebufferTextureLayer(fbo, GL_COLOR_ATTACHMENT0, id, 0,
                                   static_cast<GLint>(layer));
    if (glCheckNamedFramebufferStatus(fbo, GL_FRAMEBUFFER) !=
        GL_FRAMEBUFFER_COMPLETE) {
        SPONGE_GL_CRITICAL("Layer framebuffer is not complete!");
    }
    return { fbo, formats };
}

}  // namespace sponge::gpu
