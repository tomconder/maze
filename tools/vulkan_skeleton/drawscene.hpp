#pragma once

#include "gpumemory.hpp"
#include "pipeline.hpp"

#include <vulkan/vulkan.h>

#include <array>
#include <cstddef>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace skeleton {

// Writes `value` into the block member called `name`. Returns false when the
// block has no such member, so a renamed uniform fails the check.
bool setMember(const ReflectedBinding& block, std::byte* data,
               std::string_view name, const void* value, size_t bytes);

// Orthographic projection: x from 0 to width, y from 0 to height with y up,
// depth zero to one. Column major.
// `depth` is the depth every vertex gets, zero to one.
std::array<float, 16> orthographic(float width, float height,
                                   float depth = 0.5F);

struct TextureBinding {
    const Image* image   = nullptr;  // in SHADER_READ_ONLY_OPTIMAL
    VkSampler    sampler = VK_NULL_HANDLE;
    // The layout the image is in when the draw runs. A depth image is read in
    // DEPTH_STENCIL_READ_ONLY_OPTIMAL.
    VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
};

// What one draw needs. The vertex data is tightly packed floats, as the vertex
// shader reads them.
struct Draw {
    const ShaderModule* vertex   = nullptr;
    const ShaderModule* fragment = nullptr;
    std::string         block;  // name of the uniform block, empty for none
    std::function<bool(const ReflectedBinding&, std::byte*)> writeBlock;
    std::vector<float>                                       vertices;
    uint32_t                                                 vertexCount   = 0;
    uint32_t                                                 instanceCount = 1;
    // By the name the shader gives the binding.
    std::map<std::string, TextureBinding> textures;
    std::map<std::string, const Buffer*>  buffers;  // storage buffers
    // Storage buffers with one buffer per frame in flight. They replace
    // `buffers` of the same name.
    std::map<std::string, std::vector<const Buffer*>> frameBuffers;
    PipelineState                                     state;
};

// A pipeline plus the buffers and the descriptor sets for one Draw. The vertex
// data is static. The uniform block has one slice and one descriptor set per
// frame in flight: update(frame) rewrites the slice of a frame the GPU has
// finished, and record(..., frame) reads that slice only. The vertex data has
// one copy per frame too: updateVertices(frame, ...) replaces it, with the same
// number of floats, and a frameBuffers entry gives each frame its own storage
// buffer.
class DrawScene {
public:
    DrawScene(VkDevice device, GpuMemory& memory, const Draw& draw,
              VkFormat colorFormat, RenderTarget target, VkPipelineCache cache,
              uint32_t frames = 1);
    ~DrawScene();
    DrawScene(const DrawScene&)            = delete;
    DrawScene& operator=(const DrawScene&) = delete;

    [[nodiscard]] bool valid() const {
        return valid_;
    }

    // Writes the uniform block again into the slice of `frame`, with the
    // Draw's writeBlock. The GPU must not be reading that slice.
    bool update(uint32_t frame);

    // Replaces the vertices of `frame`. The GPU must not be reading them.
    bool updateVertices(uint32_t frame, std::span<const float> vertices);

    // Call inside a rendering scope that covers `extent`.
    void record(VkCommandBuffer commandBuffer, VkExtent2D extent,
                uint32_t frame = 0) const;

private:
    VkDevice                     device_;
    GpuMemory&                   memory_;
    RenderTarget                 target_;
    uint32_t                     vertexCount_;
    uint32_t                     instanceCount_;
    Pipeline                     pipeline_{};
    Buffer                       uniforms_{};
    std::vector<Buffer>          vertices_;
    size_t                       vertexBytes_ = 0;
    VkDescriptorPool             pool_        = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sets_;
    uint32_t                     frames_;
    VkDeviceSize                 uniformStride_ = 0;
    const ReflectedBinding*      block_         = nullptr;
    std::function<bool(const ReflectedBinding&, std::byte*)> writeBlock_;
    bool                                                     valid_ = false;
};

}  // namespace skeleton
