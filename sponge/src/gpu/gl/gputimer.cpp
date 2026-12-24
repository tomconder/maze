#include "gpu/debug/gputimer.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/gl/gl.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <vector>

namespace sponge::gpu::debug {

// gputimer.hpp spells these types without glad.
static_assert(std::is_same_v<uint32_t, GLuint>);
static_assert(std::is_same_v<uint64_t, GLuint64>);

GpuTimer::GpuTimer() {
    glCreateQueries(GL_TIME_ELAPSED, static_cast<GLsizei>(queries.size()),
                    queries.data());
    glCreateQueries(GL_TIMESTAMP, static_cast<GLsizei>(stamps.size()),
                    stamps.data());
}

GpuTimer::~GpuTimer() {
    destroyLater(ObjectKind::Query, queries);
    destroyLater(ObjectKind::Query, stamps);
}

void GpuTimer::nextFrame() {
    assert(!open);
    frame++;
    const size_t slot = frame % depth;

    // Results of the frame that last used this slot.
    for (size_t i = 0; i < counts[slot]; i++) {
        GLuint64 ns = 0;
        glGetQueryObjectui64v(queries[slot * maxPerFrame + i], GL_QUERY_RESULT,
                              &ns);
        samples.push_back({ slotFrame[slot], names[slot * maxPerFrame + i],
                            static_cast<double>(ns) / 1e6 });
    }
    if (stamped[slot]) {
        GLuint64 startNs = 0;
        GLuint64 endNs   = 0;
        glGetQueryObjectui64v(stamps[slot * 2], GL_QUERY_RESULT, &startNs);
        glGetQueryObjectui64v(stamps[slot * 2 + 1], GL_QUERY_RESULT, &endNs);
        // The first frame has no previous start to measure a period from.
        if (previousStartNs != 0) {
            frameSamples.push_back(
                { slotFrame[slot], static_cast<double>(endNs - startNs) / 1e6,
                  static_cast<double>(startNs - previousStartNs) / 1e6 });
        }
        previousStartNs = startNs;
        stamped[slot]   = false;
    }
    counts[slot]    = 0;
    slotFrame[slot] = frame;

    glQueryCounter(stamps[slot * 2], GL_TIMESTAMP);
}

void GpuTimer::endFrame() {
    assert(!open);
    const size_t slot = frame % depth;
    glQueryCounter(stamps[slot * 2 + 1], GL_TIMESTAMP);
    stamped[slot] = true;
}

void GpuTimer::begin(const std::string_view name) {
    assert(!open);
    const size_t slot = frame % depth;
    if (counts[slot] >= maxPerFrame) {
        return;
    }
    const size_t i = slot * maxPerFrame + counts[slot]++;
    names[i]       = name;
    glBeginQuery(GL_TIME_ELAPSED, queries[i]);
    open = true;
}

void GpuTimer::end() {
    if (!open) {
        return;
    }
    glEndQuery(GL_TIME_ELAPSED);
    open = false;
}

}  // namespace sponge::gpu::debug
