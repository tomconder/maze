#include "gpu/occlusionquery.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/vulkan/queries.hpp"
#include "gpu/vulkan/vulkan.hpp"

#include <array>

namespace sponge::gpu {

namespace vk = vulkan;

namespace {

constexpr int neverIssued = -1;

struct ActiveQuery {
    VkQueryPool pool  = VK_NULL_HANDLE;
    uint32_t    index = 0;
};
ActiveQuery active;

}  // namespace

// One pool for each frame slot: the GPU may still write the pool of the frame
// before. A query is reset when it starts again, and that slot has waited for
// its fence by then.
OcclusionQueries::OcclusionQueries(const size_t count) {
    if (count == 0) {
        return;
    }
    const uint32_t id =
        vk::createQuerySet(VK_QUERY_TYPE_OCCLUSION,
                           static_cast<uint32_t>(count), vk::framesInFlight);
    if (id != 0) {
        ids.push_back(id);
    }
}

OcclusionQueries::~OcclusionQueries() {
    destroyLater(ObjectKind::Query, ids);
}

void OcclusionQueries::begin(const size_t index) const {
    vk::QuerySet* set = ids.empty() ? nullptr : vk::findQuerySet(ids.front());
    auto&         s   = vk::state();
    // A query must start and end inside one rendering.
    if (set == nullptr || index >= set->lastSlot.size() ||
        s.pass.commands == VK_NULL_HANDLE) {
        return;
    }
    const auto slot = static_cast<size_t>(s.frameNumber % vk::framesInFlight);
    const VkQueryPool pool  = set->pools[slot];
    const auto        first = static_cast<uint32_t>(index);
    vkResetQueryPool(s.device.device, pool, first, 1);
    vkCmdBeginQuery(s.pass.commands, pool, first, 0);
    set->lastSlot[index] = static_cast<int>(slot);
    active               = { pool, first };
}

void OcclusionQueries::end() const {
    if (active.pool == VK_NULL_HANDLE) {
        return;
    }
    vkCmdEndQuery(vk::state().pass.commands, active.pool, active.index);
    active = {};
}

QueryResult OcclusionQueries::result(const size_t index) const {
    const vk::QuerySet* set =
        ids.empty() ? nullptr : vk::findQuerySet(ids.front());
    if (set == nullptr || index >= set->lastSlot.size() ||
        set->lastSlot[index] == neverIssued) {
        return QueryResult::NotReady;
    }
    // The value, then its availability.
    std::array<uint64_t, 2> data{};
    const VkResult          read = vkGetQueryPoolResults(
        vk::state().device.device,
        set->pools[static_cast<size_t>(set->lastSlot[index])],
        static_cast<uint32_t>(index), 1, sizeof(data), data.data(),
        sizeof(data),
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (read != VK_SUCCESS || data[1] == 0) {
        return QueryResult::NotReady;
    }
    return data[0] != 0 ? QueryResult::Visible : QueryResult::Hidden;
}

}  // namespace sponge::gpu
