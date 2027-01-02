#pragma once

#include "gpu/shader.hpp"
#include "gpu/ssbo.hpp"
#include "gpu/storagetexture.hpp"
#include "gpu/texturehandle.hpp"
#include "math/frustum.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace sponge::render {

// Occlusion culling against a depth pyramid. cull() builds the pyramid from a
// depth image, tests every object box against it on the GPU and leaves the
// answers in a buffer. The answers reach the CPU two frames later, so
// pollResults() reads the newest cull that the GPU has finished, which is the
// cull of the last frame when that frame is done. An object stays visible until
// its first answer arrives. Call cull() outside a render pass.
class HiZCuller {
public:
    // The levels of the pyramid. Keep it equal to LEVEL_COUNT in hiz.slang.
    static constexpr uint32_t levelCount = 8;

    HiZCuller(uint32_t width, uint32_t height, size_t objectCount);

    HiZCuller(const HiZCuller&)            = delete;
    HiZCuller& operator=(const HiZCuller&) = delete;

    // Makes the pyramid for a new depth size.
    void resize(uint32_t width, uint32_t height);

    // depth is the depth image of the size given to the constructor or
    // resize(). worldBounds must be objectCount long.
    void cull(gpu::TextureHandle                     depth,
              const std::vector<sponge::math::AABB>& worldBounds,
              const glm::mat4& viewProj, const glm::vec3& eyePos);

    void pollResults();

    bool isVisible(size_t index) const {
        return visible[index] != 0;
    }

private:
    // The cull writes one of these and pollResults() reads the other: a
    // buffer is free to read once its frame has finished.
    static constexpr size_t resultSlots = 2;

    void createPyramid();
    void buildPyramid(gpu::TextureHandle depth) const;

    uint32_t                                            width;
    uint32_t                                            height;
    std::shared_ptr<gpu::Shader>                        reduceShader;
    std::shared_ptr<gpu::Shader>                        cullShader;
    std::vector<gpu::StorageTexture>                    pyramid;
    gpu::SSBO                                           boundsBuffer;
    std::array<std::unique_ptr<gpu::SSBO>, resultSlots> results;
    std::vector<uint8_t>                                visible;
    std::vector<uint32_t>                               readback;
    uint64_t                                            culls = 0;
    // The frame of the cull that wrote each result slot.
    std::array<uint64_t, resultSlots> slotFrame{};
};

}  // namespace sponge::render
