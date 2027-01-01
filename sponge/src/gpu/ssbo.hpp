#pragma once

#include <cstddef>
#include <cstdint>

namespace sponge::gpu {

class SSBO final {
public:
    // A HostRead buffer is written by the GPU and read back with read().
    enum class Access : uint8_t { HostWrite, HostRead };

    explicit SSBO(std::size_t bytes, Access access = Access::HostWrite);
    ~SSBO();

    SSBO(const SSBO&)            = delete;
    SSBO& operator=(const SSBO&) = delete;

    void update(const void* data, std::size_t bytes) const;
    // Only for a HostRead buffer. Call it after the fence of the frame that
    // wrote the data.
    void read(void* out, std::size_t bytes) const;
    void bindBase(uint32_t binding) const;
    // Leaves the binding with no buffer: a shader that reads it gets zeros.
    static void unbind(uint32_t binding);

    uint32_t getId() const {
        return id;
    }

private:
    mutable uint32_t id = 0;
};

}  // namespace sponge::gpu
