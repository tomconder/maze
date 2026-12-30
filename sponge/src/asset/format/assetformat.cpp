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
#include <vector>

namespace {
using sponge::asset::MeshCluster;
using sponge::asset::PackedVertex;
using sponge::asset::ParsedImage;
using sponge::asset::ParsedMesh;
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
                           (sizeof(LightEntry) * header->lightCount);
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
    }

    return data;
}

std::size_t readMeshCount(const std::span<const uint8_t> bytes,
                          const std::string& path, std::string& error) {
    const auto* header = validate(bytes, path, error);
    return header == nullptr ? 0 : header->meshCount;
}

}  // namespace sponge::asset::model
