#pragma once

#include "gpu/format.hpp"
#include "gpu/pass.hpp"
#include "gpu/texturehandle.hpp"

#include <cstdint>

namespace sponge::gpu {

// A RGBA16F cube texture with storage for every face at every level, linearly
// filtered between levels and clamped at the edges. Owns the texture and frees
// it in the destructor.
class CubeMap final {
public:
    static constexpr uint32_t faceCount = 6;

    CubeMap(uint32_t size, uint32_t levels);
    ~CubeMap();

    CubeMap(const CubeMap&)            = delete;
    CubeMap& operator=(const CubeMap&) = delete;
    CubeMap(CubeMap&&)                 = delete;
    CubeMap& operator=(CubeMap&&)      = delete;

    TextureHandle handle() const {
        return { id };
    }

    // Fills every level from level 0.
    void generateMipmaps() const;

    // Copies level 0 of every face. Both cubes have the same size.
    void copyLevel0From(const CubeMap& source) const;

private:
    uint32_t id   = 0;
    uint32_t size = 0;
};

// A framebuffer that draws into one face of one level of a CubeMap, with an
// optional depth buffer of its own. Owns both and frees them in the
// destructor.
class CubeFaceTarget final {
public:
    CubeFaceTarget(uint32_t size, DepthFormat depth);
    ~CubeFaceTarget();

    CubeFaceTarget(const CubeFaceTarget&)            = delete;
    CubeFaceTarget& operator=(const CubeFaceTarget&) = delete;
    CubeFaceTarget(CubeFaceTarget&&)                 = delete;
    CubeFaceTarget& operator=(CubeFaceTarget&&)      = delete;

    // Points the target at face (0..5, +X -X +Y -Y +Z -Z) of level. Logs a
    // critical message when the framebuffer is not complete.
    FramebufferHandle attach(const CubeMap& cube, uint32_t level,
                             uint32_t face) const;

private:
    uint32_t      fbo      = 0;
    uint32_t      depthRbo = 0;
    TargetFormats formats;
};

}  // namespace sponge::gpu
