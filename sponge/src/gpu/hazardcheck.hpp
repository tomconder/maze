#pragma once

#include "gpu/barrier.hpp"

namespace sponge::gpu {

// A Debug build asserts that every compute write gets its barrier before the
// next shader is bound or the frame ends. It does not know which later
// command reads the data, so it also flags a write that nothing reads. The
// barrier must name the kind the dispatch declared. Render thread only.
#ifndef NDEBUG
void noteWrite(Barrier kind);
void noteBarrier(Barrier kind);
void checkNoPendingWrites();
#else
inline void noteWrite(Barrier) {}
inline void noteBarrier(Barrier) {}
inline void checkNoPendingWrites() {}
#endif

}  // namespace sponge::gpu
