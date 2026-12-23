#include "gpu/debug/gputimer.hpp"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace sponge::gpu::debug {

namespace {
double median(std::vector<double> v) {
    if (v.empty()) {
        return 0.;
    }
    std::ranges::sort(v);
    return v[v.size() / 2];
}

double mean(const std::vector<double>& v) {
    double total = 0.;
    for (const double x : v) {
        total += x;
    }
    return v.empty() ? 0. : total / static_cast<double>(v.size());
}
}  // namespace

GpuTimer::Summary GpuTimer::summary(const uint32_t warmupFrames) const {
    Summary             result;
    std::vector<double> perName;
    const auto frames = frame > warmupFrames ? frame - warmupFrames : 0;

    for (const auto& first : samples) {
        if (first.frame <= warmupFrames ||
            std::ranges::any_of(result.passes, [&first](const Stat& s) {
                return s.name == first.name;
            })) {
            continue;
        }
        perName.clear();
        for (const auto& s : samples) {
            if (s.frame > warmupFrames && s.name == first.name) {
                perName.push_back(s.ms);
            }
        }
        result.passes.push_back(
            { .name       = first.name,
              .calls      = static_cast<uint32_t>(perName.size()),
              .medianMs   = median(perName),
              .perFrameMs = frames > 0 ?
                                mean(perName) *
                                    static_cast<double>(perName.size()) /
                                    frames :
                                0. });
    }

    std::vector<double> spans;
    std::vector<double> periods;
    for (const auto& s : frameSamples) {
        if (s.frame > warmupFrames) {
            spans.push_back(s.spanMs);
            periods.push_back(s.periodMs);
        }
    }
    result.frame = { .frames       = static_cast<uint32_t>(spans.size()),
                     .spanMedian   = median(spans),
                     .spanMean     = mean(spans),
                     .periodMedian = median(periods),
                     .periodMean   = mean(periods) };
    return result;
}

}  // namespace sponge::gpu::debug
