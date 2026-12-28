#include "gpu/vulkan/queries.hpp"

#include "logging/log.hpp"

#include <unordered_map>
#include <vector>

namespace sponge::gpu::vulkan {

namespace {

// Never destroyed, as the other tables.
std::unordered_map<uint32_t, QuerySet>& sets() {
    static auto& table = *new std::unordered_map<uint32_t, QuerySet>;
    return table;
}

uint32_t nextSetId = 1;

constexpr double nanosecondsPerMs = 1e6;

}  // namespace

double timestampMs(const uint64_t start, const uint64_t end) {
    static const uint32_t validBits = [] {
        uint32_t   count  = 0;
        const auto device = state().device;
        vkGetPhysicalDeviceQueueFamilyProperties(
            device.physical_device.physical_device, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(
            device.physical_device.physical_device, &count, families.data());
        return families[state().queueFamily].timestampValidBits;
    }();
    constexpr uint32_t fullBits = 64;
    const uint64_t     mask =
        validBits >= fullBits ? ~0ULL : (1ULL << validBits) - 1ULL;
    const double period = static_cast<double>(
        state().device.physical_device.properties.limits.timestampPeriod);
    return static_cast<double>((end - start) & mask) * period /
           nanosecondsPerMs;
}

uint32_t createQuerySet(const VkQueryType type, const uint32_t count,
                        const uint32_t poolCount) {
    QuerySet set;
    set.lastSlot.assign(count, -1);
    VkQueryPoolCreateInfo info{ VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
    info.queryType  = type;
    info.queryCount = count;
    for (uint32_t i = 0; i < poolCount && i < set.pools.size(); i++) {
        if (vkCreateQueryPool(state().device.device, &info, nullptr,
                              &set.pools[i]) != VK_SUCCESS) {
            SPONGE_GPU_ERROR("Query pool of {} queries failed", count);
            for (const VkQueryPool pool : set.pools) {
                vkDestroyQueryPool(state().device.device, pool, nullptr);
            }
            return 0;
        }
    }
    const uint32_t id = nextSetId++;
    sets().emplace(id, std::move(set));
    return id;
}

QuerySet* findQuerySet(const uint32_t id) {
    const auto found = sets().find(id);
    return found == sets().end() ? nullptr : &found->second;
}

void destroyQueryPools(const uint32_t id) {
    const auto found = sets().find(id);
    if (found == sets().end()) {
        return;
    }
    for (const VkQueryPool pool : found->second.pools) {
        vkDestroyQueryPool(state().device.device, pool, nullptr);
    }
    sets().erase(found);
}

void destroyAllQueryPools() {
    while (!sets().empty()) {
        destroyQueryPools(sets().begin()->first);
    }
}

}  // namespace sponge::gpu::vulkan
