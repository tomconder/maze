#pragma once

// What the draw calls read: the shader, the vertex array and the resources the
// game bound before the draw. Only gpu/vulkan includes this header.

#include "gpu/barrier.hpp"
#include "gpu/vertexarray.hpp"
#include "gpu/vulkan/vulkan.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace sponge::gpu::vulkan {

constexpr std::size_t textureUnits = 32;
constexpr std::size_t storageSlots = 32;
constexpr std::size_t maxColors    = 4;
// Red, green, blue and alpha bits of a colour write mask.
constexpr uint8_t allChannels = 0xF;

// A uniform block of the bound shader. The staging copy belongs to the shader.
struct BoundBlock {
    uint32_t       binding = 0;
    const uint8_t* data    = nullptr;
    uint32_t       size    = 0;
    bool*          dirty   = nullptr;
    // Where the last copy to the frame's uniform memory is. A bind, and the
    // start of a frame, make it invalid.
    bool     uploaded = false;
    uint32_t offset   = 0;
    // The chunk of the frame's uniform memory that the offset is in.
    uint32_t chunk = 0;
};

struct DrawState {
    uint32_t                           program = 0;
    std::vector<BoundBlock>            blocks;
    uint32_t                           vertexArray = 0;
    VertexLayout                       layout;
    std::array<uint32_t, textureUnits> textures{};
    std::array<uint32_t, storageSlots> storage{};
    // The images a compute shader writes, by binding.
    std::array<uint32_t, storageSlots> writeImages{};
    // The write mask of each colour attachment. A pipeline state resets it.
    std::array<uint8_t, maxColors> colorMasks = [] {
        std::array<uint8_t, maxColors> masks{};
        masks.fill(allChannels);
        return masks;
    }();
    bool  polygonOffset = false;
    float offsetFactor  = 0.F;
    float offsetUnits   = 0.F;
};

DrawState& drawState();

// Runs the bound compute program. The images it writes stay in the general
// layout until the barrier for them.
void dispatchCompute(Barrier writes, uint32_t groupsX, uint32_t groupsY,
                     uint32_t groupsZ);

// Starts the uniform memory of a frame slot again. Call it when the slot opens.
void resetUniformMemory(uint32_t slot);

}  // namespace sponge::gpu::vulkan
