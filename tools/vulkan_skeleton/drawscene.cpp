#include "drawscene.hpp"

#include <spdlog/spdlog.h>

#include <cstring>
#include <map>
#include <span>

namespace skeleton {

namespace {

// The block may be in both stages. The stage that sees more members has the
// whole declaration.
const ReflectedBinding* findBlock(const Draw& draw) {
    const ReflectedBinding* found = nullptr;
    for (const ShaderModule* shader : { draw.vertex, draw.fragment }) {
        for (const ReflectedBinding& candidate : shader->bindings) {
            if (candidate.name == draw.block &&
                (found == nullptr ||
                 candidate.members.size() > found->members.size())) {
                found = &candidate;
            }
        }
    }
    return found;
}

}  // namespace

bool setMember(const ReflectedBinding& block, std::byte* data,
               std::string_view name, const void* value, size_t bytes) {
    for (const BlockMember& member : block.members) {
        if (member.name == name) {
            std::memcpy(data + member.offset, value, bytes);
            return true;
        }
    }
    spdlog::error("Block {} has no member {}", block.name, name);
    return false;
}

std::array<float, 16> orthographic(float width, float height, float depth) {
    std::array<float, 16> m{};
    m[0]  = 2.F / width;
    m[5]  = 2.F / height;
    m[10] = 0.F;
    m[12] = -1.F;
    m[13] = -1.F;
    m[14] = depth;
    m[15] = 1.F;
    return m;
}

DrawScene::DrawScene(VkDevice device, GpuMemory& memory, const Draw& draw,
                     VkFormat colorFormat, RenderTarget target,
                     VkPipelineCache cache, uint32_t frames) :
    device_(device),
    memory_(memory),
    target_(target),
    vertexCount_(draw.vertexCount),
    instanceCount_(draw.instanceCount),
    frames_(frames),
    writeBlock_(draw.writeBlock) {
    const ReflectedBinding* block = findBlock(draw);
    if (block == nullptr && !draw.block.empty()) {
        spdlog::error("No uniform block {}", draw.block);
        return;
    }

    pipeline_ = createGraphicsPipeline(device, *draw.vertex, *draw.fragment,
                                       colorFormat, target, draw.state, cache);
    if (pipeline_.pipeline == VK_NULL_HANDLE) {
        return;
    }

    block_ = block;
    if (block != nullptr) {
        const VkDeviceSize alignment = memory.uniformAlignment();
        uniformStride_ =
            (block->blockSize + alignment - 1) / alignment * alignment;
        uniforms_ = memory.createBuffer(uniformStride_ * frames_,
                                        VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                        MemoryKind::Staging);
        std::memset(uniforms_.mapped, 0, uniformStride_ * frames_);
        for (uint32_t frame = 0; frame < frames_; frame++) {
            if (!update(frame)) {
                return;
            }
        }
    }

    vertexBytes_ = draw.vertices.size() * sizeof(float);
    for (uint32_t frame = 0; frame < frames_; frame++) {
        vertices_.push_back(
            memory.createBuffer(vertexBytes_, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                MemoryKind::Staging));
        if (!updateVertices(frame, draw.vertices)) {
            return;
        }
    }

    // Every binding the two stages declare, by index. A binding in both stages
    // is the same binding.
    std::map<uint32_t, const ReflectedBinding*> bindings;
    std::map<VkDescriptorType, uint32_t>        typeCounts;
    for (const ShaderModule* shader : { draw.vertex, draw.fragment }) {
        for (const ReflectedBinding& binding : shader->bindings) {
            if (bindings.emplace(binding.binding, &binding).second) {
                typeCounts[binding.type] += binding.count;
            }
        }
    }
    std::vector<VkDescriptorPoolSize> poolSizes;
    for (const auto& [type, count] : typeCounts) {
        poolSizes.push_back({ type, count * frames_ });
    }
    VkDescriptorPoolCreateInfo poolInfo{
        VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO
    };
    poolInfo.maxSets       = frames_;
    poolInfo.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
    poolInfo.pPoolSizes    = poolSizes.data();
    vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool_);

    VkDescriptorSetAllocateInfo allocate{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO
    };
    allocate.descriptorPool = pool_;
    const std::vector<VkDescriptorSetLayout> layouts(frames_,
                                                     pipeline_.setLayout);
    sets_.resize(frames_);
    allocate.descriptorSetCount = frames_;
    allocate.pSetLayouts        = layouts.data();
    vkAllocateDescriptorSets(device, &allocate, sets_.data());

    // Bind each one by its reflected name: the uniform block is ours, textures
    // and storage buffers come from the Draw.
    for (uint32_t frame = 0; frame < frames_; frame++) {
        for (const auto& [index, binding] : bindings) {
            VkWriteDescriptorSet write{
                VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET
            };
            write.dstSet          = sets_[frame];
            write.dstBinding      = index;
            write.descriptorCount = 1;
            write.descriptorType  = binding->type;

            VkDescriptorBufferInfo bufferInfo{};
            VkDescriptorImageInfo  imageInfo{};
            if (binding->type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER &&
                block != nullptr && binding->name == draw.block) {
                bufferInfo        = { uniforms_.buffer, frame * uniformStride_,
                                      block->blockSize };
                write.pBufferInfo = &bufferInfo;
            } else if (binding->type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER &&
                       (draw.buffers.contains(binding->name) ||
                        draw.frameBuffers.contains(binding->name))) {
                const auto perFrame = draw.frameBuffers.find(binding->name);
                if (perFrame != draw.frameBuffers.end() &&
                    perFrame->second.size() != frames_) {
                    spdlog::error("{}: {} needs {} buffers", draw.vertex->name,
                                  binding->name, frames_);
                    return;
                }
                const Buffer* buffer = perFrame != draw.frameBuffers.end() ?
                                           perFrame->second[frame] :
                                           draw.buffers.at(binding->name);
                bufferInfo           = { buffer->buffer, 0, VK_WHOLE_SIZE };
                write.pBufferInfo    = &bufferInfo;
            } else if (binding->type ==
                           VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER &&
                       draw.textures.contains(binding->name)) {
                const TextureBinding& texture = draw.textures.at(binding->name);
                imageInfo        = { texture.sampler, texture.image->view,
                                     texture.layout };
                write.pImageInfo = &imageInfo;
            } else {
                spdlog::error("{}: nothing to bind at binding {} ({})",
                              draw.vertex->name, index, binding->name);
                return;
            }
            vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        }
    }
    valid_ = true;
}

DrawScene::~DrawScene() {
    vkDestroyDescriptorPool(device_, pool_, nullptr);
    for (Buffer& vertices : vertices_) {
        memory_.destroy(vertices);
    }
    memory_.destroy(uniforms_);
    destroyPipeline(device_, pipeline_);
}

bool DrawScene::update(uint32_t frame) {
    if (block_ == nullptr) {
        return true;
    }
    auto* slice =
        static_cast<std::byte*>(uniforms_.mapped) + frame * uniformStride_;
    if (!writeBlock_(*block_, slice)) {
        return false;
    }
    memory_.flush(uniforms_, frame * uniformStride_, uniformStride_);
    return true;
}

bool DrawScene::updateVertices(uint32_t               frame,
                               std::span<const float> vertices) {
    if (frame >= vertices_.size() || vertices.size_bytes() != vertexBytes_) {
        spdlog::error("Vertex update of frame {} has {} bytes, expected {}",
                      frame, vertices.size_bytes(), vertexBytes_);
        return false;
    }
    std::memcpy(vertices_[frame].mapped, vertices.data(), vertexBytes_);
    memory_.flush(vertices_[frame], 0, vertexBytes_);
    return true;
}

void DrawScene::record(VkCommandBuffer commandBuffer, VkExtent2D extent,
                       uint32_t frame) const {
    const VkViewport viewport = makeViewport(extent, target_);
    const VkRect2D   scissor{ { 0, 0 }, extent };
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      pipeline_.pipeline);
    vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            pipeline_.layout, 0, 1, &sets_[frame], 0, nullptr);
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(commandBuffer, 0, 1, &vertices_[frame].buffer,
                           &offset);
    vkCmdDraw(commandBuffer, vertexCount_, instanceCount_, 0, 0);
}

}  // namespace skeleton
