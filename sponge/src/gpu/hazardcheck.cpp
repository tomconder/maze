#include "gpu/hazardcheck.hpp"

#ifndef NDEBUG

#include <cassert>
#include <cstdint>

namespace sponge::gpu {

namespace {
// One bit per Barrier value: a write that no barrier has covered yet.
uint32_t pendingWrites = 0;

uint32_t bit(const Barrier kind) {
    return 1U << static_cast<uint32_t>(kind);
}
}  // namespace

void noteWrite(const Barrier kind) {
    pendingWrites |= bit(kind);
}

void noteBarrier(const Barrier kind) {
    pendingWrites &= ~bit(kind);
}

void checkNoPendingWrites() {
    assert(pendingWrites == 0 &&
           "a compute write has no barrier before the next shader or frame");
}

}  // namespace sponge::gpu

#endif
