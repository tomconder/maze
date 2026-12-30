#include "asset/format/assetformat.hpp"

#include "asset/format/modeldata.hpp"
#include "asset/format/vertex.hpp"

#include <fmt/format.h>
#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
using sponge::asset::MeshCluster;
using sponge::asset::PackedVertex;
using sponge::asset::ParsedImage;
using sponge::asset::ParsedMesh;
using sponge::asset::SkinVertex;
using sponge::asset::model::Header;
using sponge::asset::model::magic;
using sponge::asset::model::textureSlots;
using sponge::asset::model::version;

// A glm type and its plain-array twin in the generated header hold the same
// floats in the same order. The static_asserts in assetformat.hpp pin the
// sizes and offsets.
template <typename To, typename From>
void copyBytes(To& to, const From& from) {
    static_assert(sizeof(To) == sizeof(From));
    static_assert(std::is_trivially_copyable_v<To>);
    static_assert(std::is_trivially_copyable_v<From>);
    std::memcpy(&to, &from, sizeof(To));
}

// Texture slot order in MeshEntry::textureIndex. Works for const and
// non-const meshes.
template <typename M>
auto slotsOf(M& mesh) {
    return std::array{ &mesh.albedo,
                       &mesh.normal,
                       &mesh.occlusion,
                       &mesh.emissive,
                       &mesh.metallicRoughness,
                       &mesh.diffuseTransmissionMap };
}

// Checks magic, version and vertex layout. Returns nullptr on rejection.
const Header* validate(const std::span<const uint8_t> bytes,
                       const std::string& path, std::string& error) {
    if (bytes.size() < sizeof(Header)) {
        error = fmt::format(
            "Unable to read baked model, or it is truncated: {}", path);
        return nullptr;
    }

    const auto* header = reinterpret_cast<const Header*>(bytes.data());
    if (std::memcmp(header->magic, magic.data(), magic.size()) != 0) {
        error = fmt::format("Not a baked model: {}", path);
        return nullptr;
    }
    if (header->version != version) {
        error = fmt::format("Baked model version {}, expected {}: {}",
                            header->version, version, path);
        return nullptr;
    }
    if (header->vertexSize != sizeof(PackedVertex)) {
        error = fmt::format("Baked model vertex size {}, expected {}: {}",
                            header->vertexSize, sizeof(PackedVertex), path);
        return nullptr;
    }
    return header;
}

// Whether a channel of this path may have this many floats in a value: 3 for
// a translation or a scale, 4 for a rotation, and for weights one to the most
// targets a mesh has.
bool channelWidthFits(const uint32_t path, const uint32_t width) {
    namespace layout = sponge::asset::layout;
    switch (path) {
        case layout::CHANNEL_ROTATION:
            return width == 4;
        case layout::CHANNEL_WEIGHTS:
            return width >= 1 && width <= layout::MAX_MORPH_TARGETS;
        default:
            return width == 3;
    }
}

// Copies `count` floats at `offset` out of the file. False when they run
// past the end.
bool readFloats(const std::span<const uint8_t> bytes, const uint32_t offset,
                const uint64_t count, std::vector<float>& out) {
    const auto size = count * sizeof(float);
    if (uint64_t{ offset } + size > bytes.size()) {
        return false;
    }
    out.resize(count);
    std::memcpy(out.data(), bytes.data() + offset, size);
    return true;
}

// Fills `animation` from the node, clip and channel tables. On a bad table,
// sets error and returns false.
bool readAnimation(
    const std::span<const uint8_t> bytes, const Header& header,
    const std::span<const sponge::asset::layout::NodeEntry>      nodes,
    const std::span<const sponge::asset::layout::AnimationEntry> clips,
    const std::span<const sponge::asset::layout::ChannelEntry>   channels,
    const std::span<const sponge::asset::layout::JointEntry>     joints,
    sponge::asset::ModelAnimation& animation, const std::string& path,
    std::string& error) {
    using sponge::asset::ChannelPath;
    using sponge::asset::Interpolation;
    namespace layout = sponge::asset::layout;

    animation.nodes.resize(nodes.size());
    for (size_t i = 0; i < nodes.size(); i++) {
        const auto& entry = nodes[i];
        if (entry.parent < -1 ||
            std::cmp_greater_equal(entry.parent, nodes.size()) ||
            std::cmp_equal(entry.parent, i)) {
            error = fmt::format("Baked node {} has a bad parent: {}", i, path);
            return false;
        }
        auto& node  = animation.nodes[i];
        node.parent = entry.parent;
        copyBytes(node.translation, entry.translation);
        node.rotation = glm::quat(entry.rotation[3], entry.rotation[0],
                                  entry.rotation[1], entry.rotation[2]);
        copyBytes(node.scale, entry.scale);
    }
    // A parent chain longer than the node count is a loop.
    for (size_t i = 0; i < nodes.size(); i++) {
        size_t steps = 0;
        for (auto at = animation.nodes[i].parent; at >= 0;
             at      = animation.nodes[static_cast<size_t>(at)].parent) {
            if (++steps > nodes.size()) {
                error = fmt::format("Baked nodes have a parent loop: {}", path);
                return false;
            }
        }
    }

    animation.joints.resize(joints.size());
    for (size_t i = 0; i < joints.size(); i++) {
        if (joints[i].node >= nodes.size()) {
            error = fmt::format("Baked joint {} has a bad node: {}", i, path);
            return false;
        }
        animation.joints[i].node = joints[i].node;
        copyBytes(animation.joints[i].inverseBind, joints[i].inverseBind);
    }

    animation.clips.resize(clips.size());
    for (size_t i = 0; i < clips.size(); i++) {
        const auto& entry = clips[i];
        if (uint64_t{ entry.firstChannel } + entry.channelCount >
            header.channelCount) {
            error =
                fmt::format("Baked animation {} has bad channels: {}", i, path);
            return false;
        }
        auto& clip = animation.clips[i];
        clip.name.assign(reinterpret_cast<const char*>(entry.name),
                         strnlen(reinterpret_cast<const char*>(entry.name),
                                 layout::ANIMATION_NAME_BYTES));
        clip.duration = entry.duration;
        clip.channels.resize(entry.channelCount);
        for (uint32_t c = 0; c < entry.channelCount; c++) {
            const auto& channelEntry = channels[entry.firstChannel + c];
            if (channelEntry.node >= nodes.size() ||
                channelEntry.path > layout::CHANNEL_WEIGHTS ||
                !channelWidthFits(channelEntry.path, channelEntry.width) ||
                channelEntry.interpolation >
                    layout::INTERPOLATION_CUBIC_SPLINE ||
                channelEntry.keyCount == 0) {
                error = fmt::format("Baked animation {} has a bad channel: {}",
                                    i, path);
                return false;
            }
            const bool cubic        = channelEntry.interpolation ==
                                      layout::INTERPOLATION_CUBIC_SPLINE;
            const auto valuesPerKey = channelEntry.width * (cubic ? 3U : 1U);
            auto&      channel      = clip.channels[c];
            channel.node            = channelEntry.node;
            channel.path  = static_cast<ChannelPath>(channelEntry.path);
            channel.width = channelEntry.width;
            channel.interpolation =
                static_cast<Interpolation>(channelEntry.interpolation);
            if ((cubic && channelEntry.keyCount < 2) ||
                !readFloats(bytes, channelEntry.timesOffset,
                            channelEntry.keyCount, channel.times) ||
                !readFloats(bytes, channelEntry.valuesOffset,
                            uint64_t{ channelEntry.keyCount } * valuesPerKey,
                            channel.values)) {
                error = fmt::format("Baked animation {} has a bad channel: {}",
                                    i, path);
                return false;
            }
        }
    }
    return true;
}
}  // namespace

namespace sponge::asset::model {

ModelData read(const std::span<const uint8_t> bytes, const std::string& path,
               std::string& error) {
    const auto* header = validate(bytes, path, error);
    if (header == nullptr) {
        return {};
    }

    const auto tablesEnd = sizeof(Header) +
                           (sizeof(MeshEntry) * header->meshCount) +
                           (sizeof(TextureEntry) * header->textureCount) +
                           (sizeof(PointEntry) * header->pointCount) +
                           (sizeof(LightEntry) * header->lightCount) +
                           (sizeof(NodeEntry) * header->nodeCount) +
                           (sizeof(AnimationEntry) * header->animationCount) +
                           (sizeof(ChannelEntry) * header->channelCount) +
                           (sizeof(JointEntry) * header->jointCount);
    if (bytes.size() < tablesEnd) {
        error = fmt::format("Baked model entry tables are truncated: {}", path);
        return {};
    }

    const auto* meshEntries =
        reinterpret_cast<const MeshEntry*>(bytes.data() + sizeof(Header));
    const auto* textureEntries = reinterpret_cast<const TextureEntry*>(
        bytes.data() + sizeof(Header) +
        (sizeof(MeshEntry) * header->meshCount));

    const auto* pointEntries = reinterpret_cast<const PointEntry*>(
        bytes.data() + sizeof(Header) +
        (sizeof(MeshEntry) * header->meshCount) +
        (sizeof(TextureEntry) * header->textureCount));
    const auto* lightEntries =
        reinterpret_cast<const LightEntry*>(pointEntries + header->pointCount);
    const auto* nodeEntries =
        reinterpret_cast<const NodeEntry*>(lightEntries + header->lightCount);
    const auto* animationEntries = reinterpret_cast<const AnimationEntry*>(
        nodeEntries + header->nodeCount);
    const auto* channelEntries = reinterpret_cast<const ChannelEntry*>(
        animationEntries + header->animationCount);
    const auto* jointEntries = reinterpret_cast<const JointEntry*>(
        channelEntries + header->channelCount);

    ModelData data;

    const auto positionBytes =
        uint64_t{ header->collisionVertexCount } * sizeof(glm::vec3);
    const auto collisionIndexBytes =
        uint64_t{ header->collisionIndexCount } * sizeof(uint32_t);
    if (header->collisionVertexOffset + positionBytes > bytes.size() ||
        header->collisionIndexOffset + collisionIndexBytes > bytes.size()) {
        error = fmt::format("Baked collision runs past the end of {}", path);
        return {};
    }
    data.world.collisionPositions.resize(header->collisionVertexCount);
    std::memcpy(data.world.collisionPositions.data(),
                bytes.data() + header->collisionVertexOffset, positionBytes);
    data.world.collisionIndices.resize(header->collisionIndexCount);
    std::memcpy(data.world.collisionIndices.data(),
                bytes.data() + header->collisionIndexOffset,
                collisionIndexBytes);

    data.world.points.resize(header->pointCount);
    for (uint32_t i = 0; i < header->pointCount; i++) {
        const auto& entry = pointEntries[i];
        if (entry.kind > layout::POINT_TRIGGER) {
            error = fmt::format("Baked point {} has a bad kind: {}", i, path);
            return {};
        }
        auto& point = data.world.points[i];
        point.kind  = static_cast<PointKind>(entry.kind);
        point.name.assign(reinterpret_cast<const char*>(entry.name),
                          strnlen(reinterpret_cast<const char*>(entry.name),
                                  layout::POINT_NAME_BYTES));
        copyBytes(point.world, entry.world);
    }

    data.world.lights.resize(header->lightCount);
    for (uint32_t i = 0; i < header->lightCount; i++) {
        const auto& entry = lightEntries[i];
        if (entry.kind > layout::LIGHT_SPOT) {
            error = fmt::format("Baked light {} has a bad kind: {}", i, path);
            return {};
        }
        auto& light = data.world.lights[i];
        light.kind  = static_cast<LightKind>(entry.kind);
        copyBytes(light.color, entry.color);
        light.intensity      = entry.intensity;
        light.range          = entry.range;
        light.innerConeAngle = entry.innerConeAngle;
        light.outerConeAngle = entry.outerConeAngle;
        copyBytes(light.world, entry.world);
    }

    if (!readAnimation(bytes, *header, { nodeEntries, header->nodeCount },
                       { animationEntries, header->animationCount },
                       { channelEntries, header->channelCount },
                       { jointEntries, header->jointCount }, data.animation,
                       path, error)) {
        return {};
    }

    // One copy per unique texture, shared by index across the meshes below.
    data.images.resize(header->textureCount);
    for (uint32_t i = 0; i < header->textureCount; i++) {
        const auto& entry = textureEntries[i];
        if (entry.offset + entry.size > bytes.size()) {
            error = fmt::format("Baked texture {} runs past the end of {}", i,
                                path);
            return {};
        }
        data.images[i].name = path + "#" + std::to_string(i);
        data.images[i].ktx2.assign(bytes.begin() + entry.offset,
                                   bytes.begin() + entry.offset + entry.size);
    }

    data.meshes.resize(header->meshCount);
    for (uint32_t i = 0; i < header->meshCount; i++) {
        const auto& entry = meshEntries[i];
        auto&       mesh  = data.meshes[i];

        const auto vertexBytes = entry.vertexCount * sizeof(PackedVertex);
        const auto indexBytes  = entry.indexCount * sizeof(uint32_t);
        if (entry.vertexOffset + vertexBytes > bytes.size() ||
            entry.indexOffset + indexBytes > bytes.size()) {
            error =
                fmt::format("Baked mesh {} runs past the end of {}", i, path);
            return {};
        }

        mesh.packedVertices.resize(entry.vertexCount);
        std::memcpy(mesh.packedVertices.data(),
                    bytes.data() + entry.vertexOffset, vertexBytes);
        mesh.indices.resize(entry.indexCount);
        std::memcpy(mesh.indices.data(), bytes.data() + entry.indexOffset,
                    indexBytes);

        const auto clusterBytes = entry.clusterCount * sizeof(MeshCluster);
        if (entry.clusterCount == 0 ||
            entry.clusterOffset + clusterBytes > bytes.size()) {
            error =
                fmt::format("Baked mesh {} has no cluster table: {}", i, path);
            return {};
        }
        mesh.clusters.resize(entry.clusterCount);
        std::memcpy(mesh.clusters.data(), bytes.data() + entry.clusterOffset,
                    clusterBytes);
        // Every range must be inside the indices, and LOD0 must be one block
        // at the start: Mesh draws LOD0 as one range.
        uint32_t lod0End  = 0;
        bool     pastLod0 = false;
        for (const auto& cluster : mesh.clusters) {
            const bool lod0 = cluster.depth == 0;
            if (uint64_t{ cluster.firstIndex } + cluster.indexCount >
                    entry.indexCount ||
                (lod0 && (pastLod0 || cluster.firstIndex != lod0End))) {
                error = fmt::format("Baked mesh {} has a bad cluster table: {}",
                                    i, path);
                return {};
            }
            lod0End += lod0 ? cluster.indexCount : 0;
            pastLod0 = pastLod0 || !lod0;
        }

        size_t slot = 0;
        for (auto* image : slotsOf(mesh)) {
            const auto id = entry.textureIndex[slot];
            if (id >= 0 && id < static_cast<int32_t>(data.images.size())) {
                *image = static_cast<uint32_t>(id);
            }
            slot++;
        }

        copyBytes(mesh.baseColorFactor, entry.baseColorFactor);
        mesh.metallicFactor           = entry.metallicFactor;
        mesh.roughnessFactor          = entry.roughnessFactor;
        mesh.clearcoatFactor          = entry.clearcoatFactor;
        mesh.clearcoatRoughnessFactor = entry.clearcoatRoughnessFactor;
        // A value past Blend is a corrupt file; draw it as opaque.
        mesh.alphaMode =
            entry.alphaMode <= static_cast<uint32_t>(AlphaMode::Blend) ?
                static_cast<AlphaMode>(entry.alphaMode) :
                AlphaMode::Opaque;
        mesh.alphaCutoff = entry.alphaCutoff;
        mesh.doubleSided = entry.doubleSided != 0;
        mesh.shading = entry.shading == static_cast<uint32_t>(Shading::Unlit) ?
                           Shading::Unlit :
                           Shading::Lit;
        copyBytes(mesh.diffuseTransmission, entry.diffuseTransmission);
        copyBytes(mesh.emissiveFactor, entry.emissiveFactor);
        mesh.normalScale       = entry.normalScale;
        mesh.occlusionStrength = entry.occlusionStrength;
        copyBytes(mesh.uvTransforms, entry.uvTransforms);

        const auto instanceBytes =
            uint64_t{ entry.instanceCount } * sizeof(glm::mat4);
        if (entry.instanceOffset + instanceBytes > bytes.size()) {
            error =
                fmt::format("Baked mesh {} has no instance table: {}", i, path);
            return {};
        }
        mesh.instances.resize(entry.instanceCount);
        std::memcpy(mesh.instances.data(), bytes.data() + entry.instanceOffset,
                    instanceBytes);

        if (entry.skinOffset != 0) {
            const auto skinBytes =
                uint64_t{ entry.vertexCount } * sizeof(SkinVertex);
            if (entry.skinOffset + skinBytes > bytes.size() ||
                entry.driverNode != layout::NO_DRIVER ||
                entry.instanceCount != 0) {
                error =
                    fmt::format("Baked mesh {} has a bad skin: {}", i, path);
                return {};
            }
            mesh.skinVertices.resize(entry.vertexCount);
            std::memcpy(mesh.skinVertices.data(),
                        bytes.data() + entry.skinOffset, skinBytes);
            const bool badJoint = std::ranges::any_of(
                mesh.skinVertices, [&header](const SkinVertex& vertex) {
                    return std::ranges::any_of(
                        vertex.joints, [&header](const uint16_t joint) {
                            return joint >= header->jointCount;
                        });
                });
            if (badJoint) {
                error =
                    fmt::format("Baked mesh {} has a bad joint: {}", i, path);
                return {};
            }
        }

        if (entry.morphOffset != 0) {
            const auto targets = entry.morphTargetCount;
            const auto morphBytes =
                uint64_t{ entry.vertexCount } * targets * sizeof(MorphDelta);
            if (targets == 0 || targets > sponge::asset::maxMorphTargets ||
                entry.morphOffset + morphBytes > bytes.size() ||
                entry.morphNode < 0 ||
                std::cmp_greater_equal(entry.morphNode, header->nodeCount)) {
                error =
                    fmt::format("Baked mesh {} has a bad morph: {}", i, path);
                return {};
            }
            mesh.morphNode    = static_cast<uint32_t>(entry.morphNode);
            mesh.morphTargets = targets;
            std::copy_n(entry.morphWeights, sponge::asset::maxMorphTargets,
                        mesh.morphWeights.begin());
            mesh.morphDeltas.resize(uint64_t{ entry.vertexCount } * targets);
            std::memcpy(mesh.morphDeltas.data(),
                        bytes.data() + entry.morphOffset, morphBytes);
        }

        if (entry.driverNode == layout::NO_DRIVER) {
            continue;
        }
        if (entry.driverNode < 0 ||
            std::cmp_greater_equal(entry.driverNode, header->nodeCount) ||
            entry.instanceCount != 1) {
            error =
                fmt::format("Baked mesh {} has a bad driver node: {}", i, path);
            return {};
        }
        mesh.driverNode = static_cast<uint32_t>(entry.driverNode);
    }

    return data;
}

std::size_t readMeshCount(const std::span<const uint8_t> bytes,
                          const std::string& path, std::string& error) {
    const auto* header = validate(bytes, path, error);
    return header == nullptr ? 0 : header->meshCount;
}

}  // namespace sponge::asset::model
