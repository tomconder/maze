#include "gpu/pass.hpp"

#include "gpu/commands.hpp"
#include "gpu/gl.hpp"

#include <cassert>
#include <vector>

namespace sponge::gpu {

namespace {

struct Saved {
    bool                         viewport = false;
    std::array<GLint, 4>         rect{};
    std::optional<PipelineState> state;
};

// Render thread only.
std::vector<Saved> saved;

}  // namespace

void beginPass(const PassInfo& info) {
    // A target made by hand has to say what it holds.
    assert(info.target.id == 0 || info.target.formats.colorCount > 0);

    Saved entry;
    if (info.width != 0 && info.height != 0) {
        entry.viewport = true;
        glGetIntegerv(GL_VIEWPORT, entry.rect.data());
    }
    if (info.state) {
        entry.state = currentState();
    }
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
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (saved.empty()) {
        return;
    }
    const auto entry = saved.back();
    if (entry.viewport) {
        setViewport(entry.rect[0], entry.rect[1], entry.rect[2], entry.rect[3]);
    }
    if (entry.state) {
        apply(*entry.state);
    }
    saved.pop_back();
}

}  // namespace sponge::gpu
