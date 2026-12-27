#include "gpu/debug/gputimer.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/vulkan/queries.hpp"
#include "gpu/vulkan/vulkan.hpp"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace sponge::gpu::debug {

namespace vk = vulkan;

namespace {

constexpr double nanosecondsPerMs = 1e6;

// A ring slot has a start and an end stamp for each pass, then the start and
// the end stamp of the frame.
constexpr uint32_t stampsPerSlot(const uint32_t passes) {
    return (passes + 1) * 2;
}

// The ticks between two stamps, in ms. The counter has fewer than 64 valid
// bits on some devices, and wraps.
double elapsedMs(const uint64_t start, const uint64_t end) {
    static const uint32_t validBits = [] {
        uint32_t   count  = 0;
        const auto device = vk::state().device;
        vkGetPhysicalDeviceQueueFamilyProperties(
            device.physical_device.physical_device, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(
            device.physical_device.physical_device, &count, families.data());
        return families[vk::state().queueFamily].timestampValidBits;
    }();
    constexpr uint32_t fullBits = 64;
    const uint64_t     mask =
        validBits >= fullBits ? ~0ULL : (1ULL << validBits) - 1ULL;
    const double period = static_cast<double>(
        vk::state().device.physical_device.properties.limits.timestampPeriod);
    return static_cast<double>((end - start) & mask) * period /
           nanosecondsPerMs;
}

// The two stamps at first and first + 1, or false while the GPU has not
// written them.
bool readPair(const VkQueryPool pool, const uint32_t first, uint64_t& start,
              uint64_t& end) {
    // The value then the availability of each stamp.
    std::array<uint64_t, 4> data{};
    const VkResult          read = vkGetQueryPoolResults(
        vk::state().device.device, pool, first, 2, sizeof(data), data.data(),
        sizeof(uint64_t) * 2,
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (read != VK_SUCCESS || data[1] == 0 || data[3] == 0) {
        return false;
    }
    start = data[0];
    end   = data[2];
    return true;
}

void writeStamp(const VkQueryPool pool, const uint32_t index) {
    vk::state().dispatch.cmdWriteTimestamp2KHR(
        vk::frameCommands(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool, index);
}

}  // namespace

// queries[0] holds the id of the query set. The set has one pool with every
// slot in it.
GpuTimer::GpuTimer() {
    queries[0] = vk::createQuerySet(
        VK_QUERY_TYPE_TIMESTAMP,
        static_cast<uint32_t>(depth) * stampsPerSlot(maxPerFrame), 1);
}

GpuTimer::~GpuTimer() {
    destroyLater(ObjectKind::Query, queries[0]);
}

void GpuTimer::nextFrame() {
    assert(!open);
    frame++;
    const size_t slot = frame % depth;

    const vk::QuerySet* set = vk::findQuerySet(queries[0]);
    if (set == nullptr) {
        return;
    }
    const VkQueryPool pool = set->pools[0];
    const auto base = static_cast<uint32_t>(slot) * stampsPerSlot(maxPerFrame);

    // Results of the frame that last used this slot. A stamp that is not ready
    // gives no sample.
    uint64_t start = 0;
    uint64_t end   = 0;
    for (size_t i = 0; i < counts[slot]; i++) {
        if (readPair(pool, base + static_cast<uint32_t>(i) * 2, start, end)) {
            samples.push_back({ slotFrame[slot], names[slot * maxPerFrame + i],
                                elapsedMs(start, end) });
        }
    }
    if (stamped[slot]) {
        if (readPair(pool, base + maxPerFrame * 2, start, end)) {
            // The first frame has no previous start to measure a period from.
            if (previousStartNs != 0) {
                frameSamples.push_back({ slotFrame[slot], elapsedMs(start, end),
                                         elapsedMs(previousStartNs, start) });
            }
            previousStartNs = start;
        }
        stamped[slot] = false;
    }
    counts[slot]    = 0;
    slotFrame[slot] = frame;

    // The slot's stamps start again. The reset runs in the command buffer, in
    // order with the frames that used the slot before.
    vkCmdResetQueryPool(vk::frameCommands(), pool, base,
                        stampsPerSlot(maxPerFrame));
    writeStamp(pool, base + maxPerFrame * 2);
}

void GpuTimer::endFrame() {
    assert(!open);
    const vk::QuerySet* set = vk::findQuerySet(queries[0]);
    if (set == nullptr) {
        return;
    }
    const size_t slot = frame % depth;
    writeStamp(set->pools[0],
               static_cast<uint32_t>(slot) * stampsPerSlot(maxPerFrame) +
                   maxPerFrame * 2 + 1);
    stamped[slot] = true;
}

void GpuTimer::begin(const std::string_view name) {
    assert(!open);
    const vk::QuerySet* set  = vk::findQuerySet(queries[0]);
    const size_t        slot = frame % depth;
    if (set == nullptr || counts[slot] >= maxPerFrame) {
        return;
    }
    const size_t i                = counts[slot]++;
    names[slot * maxPerFrame + i] = name;
    writeStamp(set->pools[0],
               static_cast<uint32_t>(slot) * stampsPerSlot(maxPerFrame) +
                   static_cast<uint32_t>(i) * 2);
    open = true;
}

void GpuTimer::end() {
    if (!open) {
        return;
    }
    const vk::QuerySet* set  = vk::findQuerySet(queries[0]);
    const size_t        slot = frame % depth;
    open                     = false;
    if (set == nullptr) {
        return;
    }
    writeStamp(set->pools[0],
               static_cast<uint32_t>(slot) * stampsPerSlot(maxPerFrame) +
                   static_cast<uint32_t>(counts[slot] - 1) * 2 + 1);
}

}  // namespace sponge::gpu::debug
