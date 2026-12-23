#include "gpu/pass.hpp"

#include "gpu/commands.hpp"
#include "gpu/vulkan/dynamicstate.hpp"
#include "gpu/vulkan/targets.hpp"

#include <cassert>
#include <optional>
#include <vector>

namespace sponge::gpu {

namespace {

struct Saved {
    bool                         viewport = false;
    vulkan::Rect                 rect;
    bool                         rendering = false;
    vulkan::Suspended            outer;
    std::optional<PipelineState> state;
};

// Render thread only.
std::vector<Saved> saved;

}  // namespace

void beginPass(const PassInfo& info) {
    assert(info.target.id == 0 || info.target.formats.colorCount > 0);

    Saved entry;
    if (info.width != 0 && info.height != 0) {
        entry.viewport = true;
        entry.rect     = vulkan::currentViewport();
    }
    if (info.state) {
        entry.state = currentState();
    }

    // Vulkan has one rendering at a time. The pass that is open waits, and
    // continues at endPass().
    entry.outer     = vulkan::suspendRendering();
    entry.rendering = vulkan::beginTargetRendering(
        info.target.id, info.clearColor ? &*info.clearColor : nullptr,
        info.clearDepth ? &*info.clearDepth : nullptr);
    saved.push_back(entry);

    if (entry.viewport) {
        setViewport(0, 0, static_cast<int32_t>(info.width),
                    static_cast<int32_t>(info.height));
    }
    if (info.state) {
        apply(*info.state);
    }
    vulkan::recordDynamicState();
}

void endPass() {
    if (saved.empty()) {
        return;
    }
    const auto entry = saved.back();
    saved.pop_back();

    if (entry.rendering) {
        vulkan::endRendering();
    }
    vulkan::resumeRendering(entry.outer);
    if (entry.viewport) {
        setViewport(entry.rect.x, entry.rect.y, entry.rect.width,
                    entry.rect.height);
    }
    if (entry.state) {
        apply(*entry.state);
    }
    vulkan::recordDynamicState();
}

}  // namespace sponge::gpu
