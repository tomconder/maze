#include "gpu/deletionqueue.hpp"

#include "gpu/vulkan/images.hpp"
#include "gpu/vulkan/pipelines.hpp"
#include "gpu/vulkan/programs.hpp"
#include "gpu/vulkan/queries.hpp"
#include "gpu/vulkan/resources.hpp"

#include <deque>

namespace sponge::gpu {

namespace {

struct Pending {
    ObjectKind kind;
    uint32_t   id;
    uint64_t   frame;
};

// Oldest first, so endFrame() stops at the first object that must wait.
// Render thread only. Never destroyed: a static object can queue its buffers
// after the static destructors of this file have run.
std::deque<Pending>& pendingQueue() {
    static auto& queue = *new std::deque<Pending>;
    return queue;
}
uint64_t frameCount = 0;

void destroyNow(const ObjectKind kind, const uint32_t id) {
    switch (kind) {
        case ObjectKind::Buffer:
            vulkan::destroyBuffer(id);
            return;
        case ObjectKind::Texture:
            vulkan::destroyImage(id);
            return;
        case ObjectKind::Framebuffer:
            vulkan::destroyFramebuffer(id);
            return;
        case ObjectKind::Renderbuffer:
            vulkan::destroyImage(id);
            return;
        case ObjectKind::Program:
            vulkan::destroyProgramPipelines(id);
            vulkan::destroyProgram(id);
            return;
        // The classes of the other kinds are not on this backend yet.
        case ObjectKind::Query:
            vulkan::destroyQueryPools(id);
            return;
        case ObjectKind::VertexArray:
    }
}

}  // namespace

void destroyLater(const ObjectKind kind, const std::span<const uint32_t> ids) {
    for (const auto id : ids) {
        if (id == 0) {
            continue;
        }
        pendingQueue().push_back({ kind, id, frameCount });
    }
}

void destroyLater(const ObjectKind kind, const uint32_t id) {
    destroyLater(kind, std::span<const uint32_t>(&id, 1));
}

void endFrame() {
    frameCount++;
    while (!pendingQueue().empty() &&
           frameCount - pendingQueue().front().frame >= deletionDelayFrames) {
        destroyNow(pendingQueue().front().kind, pendingQueue().front().id);
        pendingQueue().pop_front();
    }
}

void destroyAllNow() {
    for (const auto& entry : pendingQueue()) {
        destroyNow(entry.kind, entry.id);
    }
    pendingQueue().clear();
}

}  // namespace sponge::gpu
