#include "gpu/commands.hpp"

#include "gpu/hazardcheck.hpp"
#include "gpu/vulkan/drawstate.hpp"
#include "gpu/vulkan/dynamicstate.hpp"
#include "gpu/vulkan/images.hpp"
#include "gpu/vulkan/pipelines.hpp"
#include "gpu/vulkan/resources.hpp"
#include "gpu/vulkan/targets.hpp"
#include "logging/log.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

namespace sponge::gpu {

namespace {

namespace vk = vulkan;

// A uniform block in one frame's memory starts at a multiple of this. 256 is
// the most the spec allows for minUniformBufferOffsetAlignment.
constexpr VkDeviceSize uniformAlignment  = 256;
constexpr VkDeviceSize uniformChunkBytes = 8U * 1024U * 1024U;
// A frame slot holds at most this many chunks (128 MB).
constexpr size_t uniformMaxChunks = 16;
// After this many frames, a slot frees the chunks it did not use.
constexpr uint32_t uniformTrimFrames = 300;

struct UniformChunk {
    uint32_t buffer = 0;
    VkBuffer handle = VK_NULL_HANDLE;
    void*    mapped = nullptr;
};

// The uniform blocks of one frame. A frame fills one chunk and then takes the
// next, so it can hold many draws. The chunks stay for later frames.
struct UniformMemory {
    std::vector<UniformChunk> chunks;
    size_t                    current = 0;
    VkDeviceSize              used    = 0;
    size_t                    peak    = 0;
    uint32_t                  frames  = 0;
};

std::array<UniformMemory, vk::framesInFlight> uniformMemory;

PFN_vkCmdPushDescriptorSetKHR pushDescriptors = nullptr;

// The images a compute shader wrote since the last barrier for them. They are
// in the general layout.
std::vector<uint32_t> writtenImages;

// A barrier on the memory of the storage buffers that compute shaders use.
void storageBufferBarrier(const VkCommandBuffer       commands,
                          const VkPipelineStageFlags2 srcStage,
                          const VkAccessFlags2        srcAccess,
                          const VkPipelineStageFlags2 dstStage,
                          const VkAccessFlags2        dstAccess) {
    VkMemoryBarrier2 barrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
    barrier.srcStageMask  = srcStage;
    barrier.srcAccessMask = srcAccess;
    barrier.dstStageMask  = dstStage;
    barrier.dstAccessMask = dstAccess;
    VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers    = &barrier;
    vk::state().dispatch.cmdPipelineBarrier2KHR(commands, &dependency);
}

// A 1x1 image for a unit that has no texture, or whose texture the pass draws
// to, so the descriptor is valid. A 2D one is white, the others hold zero.
// Returns 0 for a view type that has none.
uint32_t fallbackTexture(const VkImageViewType type) {
    constexpr uint32_t cubeFaces = 6;
    const auto         layered   = [](const VkImageViewType viewType,
                                      const uint32_t        layers) {
        return vk::createLayeredImage({
            .format   = VK_FORMAT_R16G16B16A16_SFLOAT,
            .viewType = viewType,
            .width    = 1,
            .height   = 1,
            .layers   = layers,
        });
    };
    switch (type) {
        case VK_IMAGE_VIEW_TYPE_2D: {
            static const uint32_t id = [] {
                constexpr std::array<uint8_t, 4> white{ 255, 255, 255, 255 };
                const vk::LevelData              level{ white, 1, 1 };
                return vk::createTexture2D(VK_FORMAT_R8G8B8A8_UNORM,
                                           std::span(&level, 1),
                                           vk::Filtering::Exact);
            }();
            return id;
        }
        case VK_IMAGE_VIEW_TYPE_2D_ARRAY: {
            static const uint32_t id = layered(type, 1);
            return id;
        }
        case VK_IMAGE_VIEW_TYPE_CUBE: {
            static const uint32_t id = layered(type, cubeFaces);
            return id;
        }
        case VK_IMAGE_VIEW_TYPE_CUBE_ARRAY: {
            static const uint32_t id = layered(type, cubeFaces);
            return id;
        }
        default:
            return 0;
    }
}

// A zero filled buffer for a storage binding that has none.
uint32_t fallbackStorage() {
    constexpr size_t      fallbackStorageBytes = 64U * 1024U;
    static const uint32_t id                   = [] {
        const std::vector<uint8_t> zero(fallbackStorageBytes);
        return vk::createBuffer(VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, zero.data(),
                                zero.size());
    }();
    return id;
}

bool isAttachmentLayout(const VkImageLayout layout) {
    return layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ||
           layout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
}

// Adds a chunk to the memory of a frame. Returns false if there is no room.
bool addChunk(UniformMemory& memory) {
    if (memory.chunks.size() >= uniformMaxChunks) {
        return false;
    }
    UniformChunk chunk;
    chunk.buffer = vk::createBuffer(VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, nullptr,
                                    uniformChunkBytes);
    vk::Buffer buffer;
    if (chunk.buffer == 0 || !vk::findBuffer(chunk.buffer, buffer)) {
        return false;
    }
    chunk.handle = buffer.handle;
    chunk.mapped = buffer.mapped;
    memory.chunks.push_back(chunk);
    return true;
}

// Copies the block to the memory of the frame and returns where it is.
bool uploadBlock(vk::BoundBlock& block, VkDeviceSize& offset) {
    auto& memory = uniformMemory[vk::state().frameNumber % vk::framesInFlight];
    if (block.uploaded && !*block.dirty) {
        offset = block.offset;
        return true;
    }

    if (block.size > uniformChunkBytes) {
        SPONGE_GPU_ERROR(
            "A uniform block of {} bytes is over the {} of a chunk", block.size,
            uniformChunkBytes);
        return false;
    }
    VkDeviceSize start = (memory.used + uniformAlignment - 1) /
                         uniformAlignment * uniformAlignment;
    if (start + block.size > uniformChunkBytes) {
        if (memory.current + 1 == memory.chunks.size() && !addChunk(memory)) {
            SPONGE_GPU_ERROR("Out of uniform memory in a frame");
            return false;
        }
        memory.current++;
        start = 0;
    }
    std::memcpy(static_cast<uint8_t*>(memory.chunks[memory.current].mapped) +
                    start,
                block.data, block.size);
    memory.used    = start + block.size;
    block.uploaded = true;
    block.offset   = static_cast<uint32_t>(start);
    block.chunk    = static_cast<uint32_t>(memory.current);
    *block.dirty   = false;
    offset         = start;
    return true;
}

// Opens a pass on the swapchain image if a draw comes with none.
bool ensurePass() {
    if (vk::state().pass.commands != VK_NULL_HANDLE) {
        return true;
    }
    if (!vk::beginBackbufferRendering(nullptr)) {
        return false;
    }
    vk::recordDynamicState();
    return true;
}

// What a push wrote to one binding: the handles of its descriptor. The next
// draw writes the binding again only when they differ.
struct PushedKey {
    uint64_t a = 0;
    uint64_t b = 0;
    uint64_t c = 0;

    bool operator==(const PushedKey&) const = default;
};

// The descriptors pushed to one bind point. A push descriptor set keeps its
// bindings until the command buffer starts recording again, another pipeline
// layout is pushed, or a draw binds sets of its own (State::descriptorEpoch),
// so until then a draw writes only the bindings that changed.
struct PushedSet {
    bool                   valid  = false;
    uint64_t               epoch  = 0;
    VkPipelineLayout       layout = VK_NULL_HANDLE;
    std::vector<PushedKey> keys;
    // The slots of the draw state and State::bindingEpoch that the keys were
    // made from. If none has changed, the keys of the textures and storage
    // buffers are the same.
    std::array<uint32_t, vk::textureUnits> textures{};
    std::array<uint32_t, vk::storageSlots> storage{};
    std::array<uint32_t, vk::storageSlots> writeImages{};
    uint64_t                               bindingEpoch = 0;
};

enum PushedSetIndex : size_t { graphicsSet, computeSet, pushedSetCount };

std::array<PushedSet, pushedSetCount> pushedSets;

template <typename Handle>
uint64_t handleBits(const Handle handle) {
    return reinterpret_cast<uint64_t>(handle);
}

// Pushes the descriptors of the bound program, one per binding of the shader.
bool pushResources(const VkCommandBuffer     commands,
                   const VkPipelineBindPoint bindPoint,
                   const vk::DrawPipeline&   pipeline) {
    auto& draw = vk::drawState();
    if (pushDescriptors == nullptr) {
        pushDescriptors =
            reinterpret_cast<PFN_vkCmdPushDescriptorSetKHR>(vkGetDeviceProcAddr(
                vk::state().device.device, "vkCmdPushDescriptorSetKHR"));
    }

    PushedSet& pushed = bindPoint == VK_PIPELINE_BIND_POINT_COMPUTE ?
                            pushedSets[computeSet] :
                            pushedSets[graphicsSet];
    const bool reuse  = pushed.valid &&
                        pushed.epoch == vk::state().descriptorEpoch &&
                        pushed.layout == pipeline.layout &&
                        pushed.keys.size() == pipeline.bindings.size();
    pushed.valid      = false;

    const uint64_t bindingEpoch = vk::state().bindingEpoch.load();
    const bool resourcesSame = reuse && pushed.bindingEpoch == bindingEpoch &&
                               pushed.textures == draw.textures &&
                               pushed.storage == draw.storage &&
                               pushed.writeImages == draw.writeImages;

    // Kept between calls so that a draw does not allocate. The writes point
    // into buffers and images, so both reserve their room first.
    static std::vector<VkWriteDescriptorSet>   writes;
    static std::vector<VkDescriptorBufferInfo> buffers;
    static std::vector<VkDescriptorImageInfo>  images;
    static std::vector<PushedKey>              keys;
    writes.clear();
    buffers.clear();
    images.clear();
    keys.clear();
    buffers.reserve(pipeline.bindings.size());
    images.reserve(pipeline.bindings.size());
    for (const vk::SetBinding& binding : pipeline.bindings) {
        if (resourcesSame &&
            binding.type != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) {
            keys.push_back(pushed.keys[keys.size()]);
            continue;
        }
        VkWriteDescriptorSet write{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        PushedKey            key;
        write.dstBinding      = binding.binding;
        write.descriptorCount = 1;
        write.descriptorType  = binding.type;

        if (binding.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) {
            const auto block = std::ranges::find(draw.blocks, binding.binding,
                                                 &vk::BoundBlock::binding);
            if (block == draw.blocks.end()) {
                SPONGE_GPU_ERROR("Uniform block {} is not bound",
                                 binding.binding);
                return false;
            }
            VkDeviceSize offset = 0;
            if (!uploadBlock(*block, offset)) {
                return false;
            }
            const auto& chunk =
                uniformMemory[vk::state().frameNumber % vk::framesInFlight]
                    .chunks[block->chunk];
            buffers.push_back({ chunk.handle, offset, block->size });
            key = { handleBits(chunk.handle), offset, block->size };
            write.pBufferInfo = &buffers.back();
        } else if (binding.type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) {
            VkBuffer     handle = VK_NULL_HANDLE;
            VkDeviceSize offset = 0;
            VkDeviceSize size   = 0;
            // A buffer the game did not bind reads as zero.
            const uint32_t id = binding.binding < draw.storage.size() ?
                                    draw.storage[binding.binding] :
                                    0;
            if (id == 0 || !vk::resolveBuffer(id, handle, offset, size)) {
                if (!vk::resolveBuffer(fallbackStorage(), handle, offset,
                                       size)) {
                    SPONGE_GPU_ERROR("Storage buffer {} is not bound",
                                     binding.binding);
                    return false;
                }
            }
            buffers.push_back({ handle, offset, size });
            key               = { handleBits(handle), offset, size };
            write.pBufferInfo = &buffers.back();
        } else if (binding.type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {
            uint32_t id = binding.binding < draw.textures.size() ?
                              draw.textures[binding.binding] :
                              0;
            // Reading an image that the pass draws to is undefined. A
            // fallback keeps the descriptor valid.
            vk::Image  image;
            const bool found = id != 0 && vk::findImage(id, image);
            if (found && isAttachmentLayout(image.layout)) {
                SPONGE_GPU_WARN("Texture {} on unit {} is still an attachment",
                                id, binding.binding);
            }
            if (!found || isAttachmentLayout(image.layout)) {
                if (!vk::findImage(fallbackTexture(binding.imageViewType),
                                   image)) {
                    SPONGE_GPU_ERROR("Texture unit {} is not bound",
                                     binding.binding);
                    return false;
                }
            }
            images.push_back({ image.sampler, image.view, image.layout });
            key = { handleBits(image.sampler), handleBits(image.view),
                    static_cast<uint64_t>(image.layout) };
            write.pImageInfo = &images.back();
        } else if (binding.type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE) {
            const uint32_t id = binding.binding < draw.writeImages.size() ?
                                    draw.writeImages[binding.binding] :
                                    0;
            vk::Image      image;
            if (id == 0 || !vk::findImage(id, image)) {
                SPONGE_GPU_ERROR("Write image {} is not bound",
                                 binding.binding);
                return false;
            }
            images.push_back(
                { VK_NULL_HANDLE, image.view, VK_IMAGE_LAYOUT_GENERAL });
            key = { 0, handleBits(image.view),
                    static_cast<uint64_t>(VK_IMAGE_LAYOUT_GENERAL) };
            write.pImageInfo = &images.back();
        } else {
            SPONGE_GPU_ERROR("Descriptor type {} is not supported",
                             static_cast<int>(binding.type));
            return false;
        }
        const size_t index = keys.size();
        keys.push_back(key);
        if (reuse && pushed.keys[index] == key) {
            continue;
        }
        writes.push_back(write);
    }
    if (!writes.empty()) {
        pushDescriptors(commands, bindPoint, pipeline.layout, 0,
                        static_cast<uint32_t>(writes.size()), writes.data());
    }

    pushed.valid  = true;
    pushed.epoch  = vk::state().descriptorEpoch;
    pushed.layout = pipeline.layout;
    std::swap(pushed.keys, keys);
    pushed.bindingEpoch = bindingEpoch;
    pushed.textures     = draw.textures;
    pushed.storage      = draw.storage;
    pushed.writeImages  = draw.writeImages;
    return true;
}

// What the draws of one command buffer bound last. A bound pipeline and
// bound vertex and index buffers stay bound until the command buffer starts
// recording again or another draw binds its own (State::descriptorEpoch), so
// until then a draw binds only what changed.
struct BoundGeometry {
    uint64_t        epoch    = 0;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    VkPipeline      pipeline = VK_NULL_HANDLE;
    VkBuffer        vertex   = VK_NULL_HANDLE;
    VkDeviceSize    vertexOffset{ 0 };
    VkBuffer        index = VK_NULL_HANDLE;
    VkDeviceSize    indexOffset{ 0 };
    // The vertex array whose buffers are bound, and State::bindingEpoch when
    // they were. The same array at the same count binds the same buffers.
    uint32_t vertexArray  = 0;
    uint64_t bindingEpoch = 0;
};

BoundGeometry boundGeometry;

bool prepareDraw(const Topology topology) {
    auto& draw = vk::drawState();
    auto& stat = vk::state().draws;
    stat.count++;
    const vk::WaitTimer prepareTimer(stat.prepare);
    if (draw.program == 0) {
        SPONGE_GPU_ERROR("A draw has no shader bound");
        return false;
    }
    if (!ensurePass()) {
        return false;
    }
    // Kept between calls so that a draw does not allocate.
    thread_local vk::DrawPipeline pipeline;
    if (!vk::pipelineFor(topology, pipeline)) {
        return false;
    }
    const VkCommandBuffer commands = vk::state().pass.commands;
    auto&                 bound    = boundGeometry;
    if (bound.epoch != vk::state().descriptorEpoch ||
        bound.commands != commands) {
        bound          = {};
        bound.epoch    = vk::state().descriptorEpoch;
        bound.commands = commands;
    }
    if (bound.pipeline != pipeline.pipeline) {
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          pipeline.pipeline);
        bound.pipeline = pipeline.pipeline;
    }
    if (draw.polygonOffset) {
        vkCmdSetDepthBias(commands, draw.offsetUnits, 0.F, draw.offsetFactor);
    }

    {
        const vk::WaitTimer pushTimer(stat.push);
        if (!pushResources(commands, VK_PIPELINE_BIND_POINT_GRAPHICS,
                           pipeline)) {
            return false;
        }
    }

    // The buffers of the vertex array.
    const uint64_t bindingEpoch = vk::state().bindingEpoch.load();
    if (draw.vertexArray != 0 && bound.vertexArray == draw.vertexArray &&
        bound.bindingEpoch == bindingEpoch) {
        return true;
    }
    vk::VertexBinding binding;
    if (!vk::findVertexBinding(draw.vertexArray, binding)) {
        return true;
    }
    VkBuffer     buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    const bool   vertexFound =
        vk::resolveBuffer(binding.vertexBuffer, buffer, offset);
    if (vertexFound &&
        (buffer != bound.vertex || offset != bound.vertexOffset)) {
        vkCmdBindVertexBuffers(commands, 0, 1, &buffer, &offset);
        bound.vertex       = buffer;
        bound.vertexOffset = offset;
    }
    const bool indexFound =
        vk::resolveBuffer(binding.indexBuffer, buffer, offset);
    if (indexFound && (buffer != bound.index || offset != bound.indexOffset)) {
        vkCmdBindIndexBuffer(commands, buffer, offset, VK_INDEX_TYPE_UINT32);
        bound.index       = buffer;
        bound.indexOffset = offset;
    }
    // A buffer that is set but did not resolve is tried again on the next draw.
    if ((vertexFound || binding.vertexBuffer == 0) &&
        (indexFound || binding.indexBuffer == 0)) {
        bound.vertexArray  = draw.vertexArray;
        bound.bindingEpoch = bindingEpoch;
    }
    return true;
}

}  // namespace

namespace vulkan {

DrawState& drawState() {
    static DrawState& instance = *new DrawState;
    return instance;
}

void resetUniformMemory(const uint32_t slot) {
    auto& memory = uniformMemory[slot];
    if (memory.chunks.empty()) {
        addChunk(memory);
    }
    memory.peak = std::max(memory.peak, memory.current + 1);
    if (++memory.frames >= uniformTrimFrames) {
        while (memory.chunks.size() > memory.peak) {
            destroyBuffer(memory.chunks.back().buffer);
            memory.chunks.pop_back();
        }
        memory.peak   = 0;
        memory.frames = 0;
    }
    memory.current = 0;
    memory.used    = 0;
    // A block has to be copied again into the memory of the new frame.
    for (auto& block : drawState().blocks) {
        block.uploaded = false;
    }
}

void dispatchCompute(const Barrier writes, const uint32_t groupsX,
                     const uint32_t groupsY, const uint32_t groupsZ) {
    const auto&  draw = drawState();
    DrawPipeline pipeline;
    if (!computePipelineFor(pipeline)) {
        return;
    }

    // Vulkan runs a dispatch outside a rendering.
    const Suspended       suspended = suspendRendering();
    const VkCommandBuffer commands  = frameCommands();

    for (const SetBinding& binding : pipeline.bindings) {
        if (binding.type != VK_DESCRIPTOR_TYPE_STORAGE_IMAGE ||
            binding.binding >= draw.writeImages.size()) {
            continue;
        }
        const uint32_t id = draw.writeImages[binding.binding];
        transition(commands, id, VK_IMAGE_LAYOUT_GENERAL);
        if (std::ranges::find(writtenImages, id) == writtenImages.end()) {
            writtenImages.push_back(id);
        }
    }
    // A dispatch of an earlier frame may still read or write the buffers.
    if (writes == Barrier::StorageBuffer) {
        storageBufferBarrier(commands, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                             VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                                 VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                             VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                             VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                                 VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    }

    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE,
                      pipeline.pipeline);
    if (pushResources(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline)) {
        vkCmdDispatch(commands, groupsX, groupsY, groupsZ);
    }
    resumeRendering(suspended);
}

}  // namespace vulkan

void bindWriteImage(const uint32_t unit, const TextureHandle texture,
                    const ColorFormat) {
    auto& writeImages = vulkan::drawState().writeImages;
    if (unit >= writeImages.size()) {
        SPONGE_GPU_ERROR("Write image unit {} is out of range", unit);
        return;
    }
    writeImages[unit] = texture.id;
}

void barrier(const Barrier kind) {
    noteBarrier(kind);
    switch (kind) {
        case Barrier::StorageBuffer: {
            const auto suspended = vulkan::suspendRendering();
            storageBufferBarrier(vulkan::frameCommands(),
                                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                 VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                 VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                 VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
            vulkan::resumeRendering(suspended);
            return;
        }
        case Barrier::SampledTexture: {
            if (writtenImages.empty()) {
                return;
            }
            // The images go back to the layout a shader samples them in.
            const auto suspended = vulkan::suspendRendering();
            for (const uint32_t id : writtenImages) {
                vulkan::transition(vulkan::frameCommands(), id,
                                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            }
            writtenImages.clear();
            vulkan::resumeRendering(suspended);
            return;
        }
    }
}

void drawArrays(const Topology topology, const uint32_t vertexCount) {
    if (prepareDraw(topology)) {
        vkCmdDraw(vulkan::state().pass.commands, vertexCount, 1, 0, 0);
    }
}

void drawArraysInstanced(const Topology topology, const uint32_t vertexCount,
                         const uint32_t instanceCount) {
    if (prepareDraw(topology)) {
        vkCmdDraw(vulkan::state().pass.commands, vertexCount, instanceCount, 0,
                  0);
    }
}

void drawIndexed(const IndexRange& range) {
    if (prepareDraw(Topology::Triangles)) {
        vkCmdDrawIndexed(vulkan::state().pass.commands, range.indexCount,
                         range.instanceCount, range.firstIndex,
                         range.baseVertex, range.firstInstance);
    }
}

void multiDrawIndexed(const std::span<const IndexRange> ranges) {
    if (ranges.empty() || !prepareDraw(Topology::Triangles)) {
        return;
    }
    for (const auto& range : ranges) {
        vkCmdDrawIndexed(vulkan::state().pass.commands, range.indexCount,
                         range.instanceCount, range.firstIndex,
                         range.baseVertex, range.firstInstance);
    }
}

void enablePolygonOffset(const float factor, const float units) {
    auto& draw         = vulkan::drawState();
    draw.polygonOffset = true;
    draw.offsetFactor  = factor;
    draw.offsetUnits   = units;
}

void disablePolygonOffset() {
    vulkan::drawState().polygonOffset = false;
}

}  // namespace sponge::gpu
