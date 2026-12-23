#include "gpu/deletionqueue.hpp"

#include "gpu/gl/gl.hpp"

#include <deque>

namespace sponge::gpu {

namespace {

struct Pending {
    ObjectKind kind;
    uint32_t   id;
    uint64_t   frame;
};

// Oldest first, so endFrame() stops at the first object that must wait.
// Render thread only.
std::deque<Pending> pending;
uint64_t            frameCount = 0;

void destroyNow(const ObjectKind kind, uint32_t id) {
    switch (kind) {
        case ObjectKind::Texture:
            glDeleteTextures(1, &id);
            return;
        case ObjectKind::Buffer:
            glDeleteBuffers(1, &id);
            return;
        case ObjectKind::Framebuffer:
            glDeleteFramebuffers(1, &id);
            return;
        case ObjectKind::Renderbuffer:
            glDeleteRenderbuffers(1, &id);
            return;
        case ObjectKind::VertexArray:
            glDeleteVertexArrays(1, &id);
            return;
        case ObjectKind::Query:
            glDeleteQueries(1, &id);
            return;
        case ObjectKind::Program:
            glDeleteProgram(id);
            return;
    }
}

}  // namespace

void destroyLater(const ObjectKind kind, const std::span<const uint32_t> ids) {
    for (const auto id : ids) {
        // GL ignores name 0, so an object that was never made needs no wait.
        if (id == 0) {
            continue;
        }
        pending.push_back({ kind, id, frameCount });
    }
}

void destroyLater(const ObjectKind kind, const uint32_t id) {
    destroyLater(kind, std::span<const uint32_t>(&id, 1));
}

void endFrame() {
    frameCount++;
    while (!pending.empty() &&
           frameCount - pending.front().frame >= deletionDelayFrames) {
        destroyNow(pending.front().kind, pending.front().id);
        pending.pop_front();
    }
}

void destroyAllNow() {
    for (const auto& entry : pending) {
        destroyNow(entry.kind, entry.id);
    }
    pending.clear();
}

}  // namespace sponge::gpu
