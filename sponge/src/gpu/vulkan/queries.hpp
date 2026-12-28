#pragma once

// The query pools of OcclusionQueries and GpuTimer. A set has a pool for each
// frame slot, or one pool when poolCount is 1. Render thread only.

#include "gpu/vulkan/vulkan.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace sponge::gpu::vulkan {

struct QuerySet {
    std::array<VkQueryPool, framesInFlight> pools{};
    // The pool of the last use of each query, or -1 for a query not used yet.
    std::vector<int> lastSlot;
};

// Returns an id above 0, or 0 when a pool failed.
uint32_t createQuerySet(VkQueryType type, uint32_t count, uint32_t poolCount);

// The ticks between two timestamps, in ms. The counter has fewer than 64 valid
// bits on some devices, and wraps.
double timestampMs(uint64_t start, uint64_t end);

// Null for an id that is not a set.
QuerySet* findQuerySet(uint32_t id);

// Destroys the pools of a set. The deletion queue calls it.
void destroyQueryPools(uint32_t id);

// Destroys every pool left. Call it before the device goes.
void destroyAllQueryPools();

}  // namespace sponge::gpu::vulkan
