#pragma once

#include "gpu/format.hpp"
#include "gpu/texturehandle.hpp"

#include <cstdint>

namespace sponge::gpu {

// A linearly filtered (R32F: nearest), edge clamped 2D texture that a compute
// shader writes through an image and a later pass samples. Owns the texture and
// frees it in the destructor. A side of 0 becomes 1.
class StorageTexture final {
public:
    StorageTexture(uint32_t width, uint32_t height, ColorFormat format);
    ~StorageTexture();

    StorageTexture(const StorageTexture&)            = delete;
    StorageTexture& operator=(const StorageTexture&) = delete;
    StorageTexture(StorageTexture&& other) noexcept;
    StorageTexture& operator=(StorageTexture&&) = delete;

    TextureHandle handle() const {
        return { id };
    }

private:
    uint32_t id = 0;
};

// A nearest filtered, repeating 2D texture filled once from float data, one
// float per channel, row 0 first. For small tiling data such as noise. Owns
// the texture and frees it in the destructor.
class TilingTexture final {
public:
    TilingTexture(uint32_t width, uint32_t height, ColorFormat format,
                  const float* data);
    ~TilingTexture();

    TilingTexture(const TilingTexture&)            = delete;
    TilingTexture& operator=(const TilingTexture&) = delete;
    TilingTexture(TilingTexture&&)                 = delete;
    TilingTexture& operator=(TilingTexture&&)      = delete;

    TextureHandle handle() const {
        return { id };
    }

private:
    uint32_t id = 0;
};

}  // namespace sponge::gpu
