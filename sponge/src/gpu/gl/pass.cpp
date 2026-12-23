#include "gpu/pass.hpp"

#include "gpu/commands.hpp"
#include "gpu/gl/gl.hpp"

#include <algorithm>
#include <cassert>
#include <vector>

namespace sponge::gpu {

namespace {

struct Saved {
    bool                         viewport = false;
    std::array<GLint, 4>         rect{};
    GLint                        framebuffer = 0;
    std::optional<PipelineState> state;
};

// Render thread only.
std::vector<Saved> saved;

#ifndef NDEBUG
bool isRead(const PassInfo& info, const GLenum attachment) {
    GLint type = GL_NONE;
    glGetNamedFramebufferAttachmentParameteriv(
        info.target.id, attachment, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE,
        &type);
    if (type != GL_TEXTURE) {
        return false;
    }

    GLint name = 0;
    glGetNamedFramebufferAttachmentParameteriv(
        info.target.id, attachment, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME,
        &name);
    return std::ranges::any_of(info.reads, [name](const TextureHandle read) {
        return read.id == static_cast<uint32_t>(name);
    });
}

// A pass that samples one of its own attachments reads undefined data.
bool hasFeedbackLoop(const PassInfo& info) {
    if (info.target.id == 0) {
        return false;
    }

    for (uint32_t i = 0; i < info.target.formats.colorCount; ++i) {
        if (isRead(info, GL_COLOR_ATTACHMENT0 + i)) {
            return true;
        }
    }
    return info.target.formats.depth != DepthFormat::None &&
           isRead(info, GL_DEPTH_ATTACHMENT);
}
#endif

}  // namespace

void beginPass(const PassInfo& info) {
    // A target made by hand has to say what it holds.
    assert(info.target.id == 0 || info.target.formats.colorCount > 0);
    assert(!hasFeedbackLoop(info) && "pass samples one of its own attachments");

    Saved entry;
    if (info.width != 0 && info.height != 0) {
        entry.viewport = true;
        glGetIntegerv(GL_VIEWPORT, entry.rect.data());
    }
    if (info.state) {
        entry.state = currentState();
    }
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &entry.framebuffer);
    saved.push_back(entry);

    glBindFramebuffer(GL_FRAMEBUFFER, info.target.id);
    if (entry.viewport) {
        setViewport(0, 0, static_cast<int32_t>(info.width),
                    static_cast<int32_t>(info.height));
    }

    if (info.state) {
        apply(*info.state);
    }

    if (info.clearColor || info.clearDepth) {
        const auto before = currentState();
        setDepthWrite(true);
        setColorMask(true);
        if (info.clearColor) {
            glClearNamedFramebufferfv(info.target.id, GL_COLOR, 0,
                                      info.clearColor->data());
        }
        if (info.clearDepth) {
            glClearNamedFramebufferfv(info.target.id, GL_DEPTH, 0,
                                      &*info.clearDepth);
        }
        setDepthWrite(before.depthWrite);
        setColorMask(before.colorWrite);
    }
}

void endPass() {
    if (saved.empty()) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return;
    }
    const auto entry = saved.back();
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(entry.framebuffer));
    if (entry.viewport) {
        setViewport(entry.rect[0], entry.rect[1], entry.rect[2], entry.rect[3]);
    }
    if (entry.state) {
        apply(*entry.state);
    }
    saved.pop_back();
}

}  // namespace sponge::gpu
