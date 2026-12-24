#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace sponge::gpu {

enum class QueryResult : uint8_t {
    // The GPU has not finished the query yet.
    NotReady,
    // No sample passed the depth test.
    Hidden,
    // At least one sample passed the depth test.
    Visible,
};

// A fixed number of "any sample passed" occlusion queries. Owns them and
// frees them in the destructor.
class OcclusionQueries final {
public:
    explicit OcclusionQueries(size_t count);
    ~OcclusionQueries();

    OcclusionQueries(const OcclusionQueries&)            = delete;
    OcclusionQueries& operator=(const OcclusionQueries&) = delete;
    OcclusionQueries(OcclusionQueries&&)                 = delete;
    OcclusionQueries& operator=(OcclusionQueries&&)      = delete;

    // The draws between begin() and end() count toward query index.
    void begin(size_t index) const;
    void end() const;

    // A query that has never run has no result.
    QueryResult result(size_t index) const;

private:
    std::vector<uint32_t> ids;
};

}  // namespace sponge::gpu
