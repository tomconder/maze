#pragma once

#include <cstddef>
#include <cstdint>

namespace sponge::gpu {

class SSBO final {
public:
    explicit SSBO(std::size_t bytes);
    ~SSBO();

    SSBO(const SSBO&)            = delete;
    SSBO& operator=(const SSBO&) = delete;

    void update(const void* data, std::size_t bytes) const;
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
