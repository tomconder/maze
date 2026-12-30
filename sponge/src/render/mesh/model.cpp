#include "render/mesh/model.hpp"

#include "asset/assetfiles.hpp"
#include "asset/format/assetformat.hpp"
#include "debug/profiler.hpp"
#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"
#include "gpu/debug/gpuprofiler.hpp"
#include "logging/log.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {
// Moves face culling to `wanted` and records it, so a run of meshes that
// agree makes no GPU call.
void setCulling(bool& current, const bool wanted) {
    if (current == wanted) {
        return;
    }
    sponge::gpu::setCullFace(wanted);
    current = wanted;
}

// Slang-generated layout locations for pbr.vert.slang
constexpr uint32_t positionLoc = 0;
constexpr uint32_t texCoordLoc = 1;
constexpr uint32_t normalLoc   = 2;
constexpr uint32_t tangentLoc  = 3;
constexpr uint32_t colorLoc    = 4;

// Binding of the instance matrices in the mesh vertex shaders.
constexpr uint32_t instanceBinding = 11;

// A clip is sampled this often to find the space its meshes move through, and
// no more than maxSweepSamples times.
constexpr float    sweepStep       = 1.F / 30.F;
constexpr uint32_t maxSweepSamples = 600;

// The most instances in one tile. A tile has one bounds box, one frustum and
// occlusion test and one LOD cut, so smaller tiles cull and cut finer and
// cost more draws.
constexpr size_t maxTileInstances = 64;

// Splits the instances into tiles of at most maxTileInstances, by halving the
// longest side of their positions until the tiles are small enough.
void splitTiles(std::vector<glm::mat4>               instances,
                std::vector<std::vector<glm::mat4>>& tiles) {
    if (instances.size() <= maxTileInstances) {
        tiles.push_back(std::move(instances));
        return;
    }
    glm::vec3 low(std::numeric_limits<float>::max());
    glm::vec3 high(std::numeric_limits<float>::lowest());
    for (const auto& matrix : instances) {
        low  = glm::min(low, glm::vec3(matrix[3]));
        high = glm::max(high, glm::vec3(matrix[3]));
    }
    const auto size = high - low;
    const int  axis = size.x >= size.y && size.x >= size.z ? 0 :
                      size.y >= size.z                     ? 1 :
                                                             2;
    const auto middle =
        instances.begin() + static_cast<std::ptrdiff_t>(instances.size() / 2);
    std::nth_element(instances.begin(), middle, instances.end(),
                     [axis](const glm::mat4& a, const glm::mat4& b) {
                         return a[3][axis] < b[3][axis];
                     });
    splitTiles({ instances.begin(), middle }, tiles);
    splitTiles({ middle, instances.end() }, tiles);
}

std::vector<std::vector<glm::mat4>>
    splitInstances(const std::span<const glm::mat4> instances) {
    std::vector<std::vector<glm::mat4>> tiles;
    splitTiles({ instances.begin(), instances.end() }, tiles);
    return tiles;
}

sponge::gpu::TextureWrap textureWrap(const sponge::asset::Wrap wrap) {
    switch (wrap) {
        case sponge::asset::Wrap::MirroredRepeat:
            return sponge::gpu::TextureWrap::MirroredRepeat;
        case sponge::asset::Wrap::ClampToEdge:
            return sponge::gpu::TextureWrap::ClampToEdge;
        case sponge::asset::Wrap::Repeat:
            break;
    }
    return sponge::gpu::TextureWrap::Repeat;
}

}  // namespace

namespace sponge::render {
using gpu::AssetManager;

Model::Model(std::vector<std::shared_ptr<Mesh>>&& builtMeshes,
             sponge::asset::ModelWorld            modelWorld,
             sponge::asset::ModelAnimation        modelAnimation) :
    world(std::move(modelWorld)) {
    for (const auto& mesh : builtMeshes) {
        numIndices += mesh->getNumIndices();
        numVertices += mesh->getNumVertices();
    }
    meshes = std::move(builtMeshes);
    if (!modelAnimation.clips.empty()) {
        animator = std::make_unique<Animator>(std::move(modelAnimation));
    }
    packMeshes();
}

void Model::packMeshes() {
    if (meshes.empty()) {
        return;
    }

    std::vector<sponge::asset::PackedVertex> vertices;
    std::vector<uint32_t>                    indices;
    vertices.reserve(numVertices);
    indices.reserve(numIndices);
    std::vector<std::shared_ptr<Mesh>> packed;
    packed.reserve(meshes.size());
    for (const auto& mesh : meshes) {
        maskedMeshes = maskedMeshes || mesh->alphaPass() == AlphaPass::Masked;
        blendedMeshes =
            blendedMeshes || mesh->alphaPass() == AlphaPass::Blended;
        mesh->setDrawRange(static_cast<int32_t>(vertices.size()),
                           static_cast<uint32_t>(indices.size()));
        const auto meshVertices = mesh->getVertices();
        const auto meshIndices  = mesh->getIndices();
        vertices.insert(vertices.end(), meshVertices.begin(),
                        meshVertices.end());
        indices.insert(indices.end(), meshIndices.begin(), meshIndices.end());
        mesh->freeGeometry();

        if (!mesh->isInstanced()) {
            packed.push_back(mesh);
            continue;
        }
        // One mesh per tile of instances, all drawing the same vertices:
        // each tile is culled and cut for its LOD on its own.
        for (auto& tile : splitInstances(mesh->getInstances())) {
            auto copy = std::make_shared<Mesh>(*mesh);
            copy->setInstances(std::move(tile));
            packed.push_back(std::move(copy));
        }
    }
    meshes = std::move(packed);

    vbo = std::make_unique<gpu::VertexBuffer>(
        vertices.data(), vertices.size() * sizeof(sponge::asset::PackedVertex));
    ebo = std::make_unique<gpu::IndexBuffer>(indices.data(),
                                             indices.size() * sizeof(uint32_t));
    std::vector<glm::mat4> matrices{ glm::mat4(1.F) };
    for (const auto& mesh : meshes) {
        if (!mesh->isInstanced()) {
            continue;
        }
        const auto instances = mesh->getInstances();
        mesh->setInstanceRange(static_cast<uint32_t>(matrices.size()),
                               static_cast<uint32_t>(instances.size()));
        if (animator && mesh->getDriverNode() && instances.size() == 1) {
            moving.push_back(
                { .mesh = static_cast<size_t>(&mesh - meshes.data()),
                  .node = *mesh->getDriverNode(),
                  .slot = mesh->getFirstInstance(),
                  .rest = instances[0] });
        }
        matrices.insert(matrices.end(), instances.begin(), instances.end());
        mesh->freeInstances();
    }
    matrixCount = static_cast<uint32_t>(matrices.size());
    if (!moving.empty()) {
        for (const auto& mover : moving) {
            movingNodes.push_back(mover.node);
        }
        poses.resize(moving.size());
        // The previous pose is the pose at rest until the first poseAt().
        matrixHistory = matrices;
        matrixHistory.insert(matrixHistory.end(), matrices.begin(),
                             matrices.end());
        matrices = matrixHistory;
        sweepMovingBounds();
    }
    instanceBuffer =
        std::make_unique<gpu::SSBO>(matrices.size() * sizeof(glm::mat4));
    instanceBuffer->update(matrices.data(),
                           matrices.size() * sizeof(glm::mat4));

    vao = std::make_unique<gpu::VertexArray>();
    vao->setVertexBuffer(*vbo, sizeof(sponge::asset::PackedVertex));
    vao->setIndexBuffer(*ebo);
    vao->addAttribute(positionLoc, 3,
                      offsetof(sponge::asset::PackedVertex, position));
    vao->addAttribute(texCoordLoc, 2,
                      offsetof(sponge::asset::PackedVertex, texCoords));
    vao->addPackedAttribute(normalLoc,
                            offsetof(sponge::asset::PackedVertex, normal));
    vao->addPackedAttribute(tangentLoc,
                            offsetof(sponge::asset::PackedVertex, tangent));
    vao->addColorAttribute(colorLoc,
                           offsetof(sponge::asset::PackedVertex, color));
}

void Model::sweepMovingBounds() {
    for (uint32_t clip = 0; clip < animator->clipCount(); clip++) {
        const auto duration = animator->duration(clip);
        const auto samples  = std::clamp(
            static_cast<uint32_t>(std::ceil(duration / sweepStep)) + 1U, 2U,
            maxSweepSamples);
        for (uint32_t sample = 0; sample < samples; sample++) {
            const auto time = duration * static_cast<float>(sample) /
                              static_cast<float>(samples - 1);
            animator->pose(clip, time, movingNodes, poses);
            for (size_t i = 0; i < moving.size(); i++) {
                const glm::mat4 placed = poses[i] * moving[i].rest;
                meshes[moving[i].mesh]->sweepInstances({ &placed, 1 });
            }
        }
    }
}

void Model::poseAt(const uint32_t clip, const float time) {
    if (moving.empty()) {
        return;
    }
    animator->pose(clip, time, movingNodes, poses);
    const auto current  = matrixHistory.begin();
    const auto previous = current + matrixCount;
    std::copy(current, previous, previous);
    for (size_t i = 0; i < moving.size(); i++) {
        matrixHistory[moving[i].slot] = poses[i] * moving[i].rest;
    }
    poseMoved = !std::equal(current, previous, previous);
}

void Model::uploadPose() const {
    if (moving.empty()) {
        return;
    }
    instanceBuffer->update(matrixHistory.data(),
                           matrixHistory.size() * sizeof(glm::mat4));
}

ModelData Model::parse(const ModelCreateInfo& createInfo) {
    assert(!createInfo.path.empty());
    SPONGE_GPU_INFO("Loading model file: [{}, {}]", createInfo.name,
                    createInfo.path);

    std::string error;
    const auto  bytes = sponge::asset::read(createInfo.path, error);
    ModelData   data;
    if (error.empty()) {
        data = sponge::asset::model::read(bytes, createInfo.path, error);
    }
    if (!error.empty()) {
        SPONGE_GPU_ERROR("{}", error);
    }
    if (createInfo.instances.empty()) {
        return data;
    }
    for (auto& mesh : data.meshes) {
        if (mesh.instances.empty()) {
            mesh.instances = createInfo.instances;
            continue;
        }
        std::vector<glm::mat4> placed;
        placed.reserve(createInfo.instances.size() * mesh.instances.size());
        for (const auto& outer : createInfo.instances) {
            for (const auto& inner : mesh.instances) {
                placed.push_back(outer * inner);
            }
        }
        mesh.instances = std::move(placed);
    }
    return data;
}

std::size_t Model::countMeshes(const ModelCreateInfo& createInfo) {
    std::string error;
    const auto  bytes = sponge::asset::read(
        createInfo.path, error, sizeof(sponge::asset::model::Header));
    std::size_t count = 0;
    if (error.empty()) {
        count =
            sponge::asset::model::readMeshCount(bytes, createInfo.path, error);
    }
    if (!error.empty()) {
        SPONGE_GPU_ERROR("{}", error);
    }
    return count;
}

std::shared_ptr<Mesh> Model::buildMesh(ParsedMesh&&                 parsedMesh,
                                       std::span<const ParsedImage> images) {
    // captured before the moves below: arg evaluation order is unspecified
    const auto vertexCount = parsedMesh.packedVertices.size();
    const auto indexCount  = parsedMesh.indices.size();
    auto       clusters    = std::move(parsedMesh.clusters);

    std::vector<std::shared_ptr<gpu::Texture>> textures;
    if (auto albedo = buildTexture(parsedMesh.albedo, images,
                                   parsedMesh.uvTransforms.albedo)) {
        textures.emplace_back(std::move(albedo));
    }

    auto mesh = std::make_shared<Mesh>(
        std::move(parsedMesh.packedVertices), vertexCount,
        std::move(parsedMesh.indices), indexCount, std::move(textures),
        buildTexture(parsedMesh.normal, images, parsedMesh.uvTransforms.normal),
        buildTexture(parsedMesh.occlusion, images,
                     parsedMesh.uvTransforms.occlusion),
        buildTexture(parsedMesh.emissive, images,
                     parsedMesh.uvTransforms.emissive),
        buildTexture(parsedMesh.metallicRoughness, images,
                     parsedMesh.uvTransforms.metallicRoughness),
        buildTexture(parsedMesh.diffuseTransmissionMap, images,
                     parsedMesh.uvTransforms.diffuseTransmission),
        parsedMesh.metallicFactor, parsedMesh.roughnessFactor,
        parsedMesh.clearcoatFactor, parsedMesh.clearcoatRoughnessFactor,
        parsedMesh.diffuseTransmission, parsedMesh.baseColorFactor,
        parsedMesh.alphaMode, parsedMesh.alphaCutoff, parsedMesh.doubleSided,
        parsedMesh.uvTransforms, parsedMesh.emissiveFactor,
        parsedMesh.normalScale, parsedMesh.occlusionStrength,
        parsedMesh.shading);
    mesh->setClusters(std::move(clusters));
    if (!parsedMesh.instances.empty()) {
        mesh->setInstances(std::move(parsedMesh.instances));
    }
    if (parsedMesh.driverNode) {
        mesh->setDriverNode(*parsedMesh.driverNode);
    }
    return mesh;
}

std::shared_ptr<gpu::Texture>
    Model::buildTexture(const std::optional<uint32_t>      image,
                        const std::span<const ParsedImage> images,
                        const sponge::asset::UVTransform&  sampling) {
    if (!image) {
        return nullptr;
    }
    assert(*image < images.size());
    const auto& parsed = images[*image];

    // Every image in a baked model is a whole KTX2 file. The texture cache
    // keys on the name, and the wrap modes are part of the texture, so a
    // non-default pair makes its own entry. The image is then uploaded once
    // for each pair it is used with.
    const auto wrapS = textureWrap(sampling.wrapS);
    const auto wrapT = textureWrap(sampling.wrapT);
    auto       name  = parsed.name;
    if (wrapS != gpu::TextureWrap::Repeat ||
        wrapT != gpu::TextureWrap::Repeat) {
        name += "#wrap" + std::to_string(static_cast<int>(wrapS)) +
                std::to_string(static_cast<int>(wrapT));
    }
    const gpu::TextureCreateInfo textureCreateInfo{
        .name  = name,
        .path  = "",
        .ktx2  = parsed.ktx2,
        .wrapS = wrapS,
        .wrapT = wrapT,
    };
    return AssetManager::createTexture(textureCreateInfo);
}

size_t Model::render(const std::shared_ptr<gpu::Shader>& shader,
                     const AlphaPass                     pass) const {
    return render(shader, {}, pass);
}

size_t Model::render(
    const std::shared_ptr<gpu::Shader>& shader,
    const std::span<const uint8_t> meshVisible, const AlphaPass pass,
    const std::span<const sponge::math::MeshCut>    meshCuts,
    const std::span<const sponge::math::IndexRange> ranges) const {
    SPONGE_PROFILE;
    SPONGE_PROFILE_GPU("render model culled");

    if (!vao) {
        return 0;
    }
    vao->bind();
    instanceBuffer->bindBase(instanceBinding);
    // Face culling is on by default (RendererAPI). A double-sided mesh turns it
    // off for its own draw; the run ends with it back on.
    bool   culling = true;
    size_t drawn   = 0;
    for (size_t i = 0; i < meshes.size(); i++) {
        if (!meshes[i]->drawnIn(pass)) {
            continue;
        }
        if (meshVisible.empty() || meshVisible[i] != 0) {
            setCulling(culling, !meshes[i]->isDoubleSided());
            const auto cut =
                meshCuts.empty() ? sponge::math::MeshCut{} : meshCuts[i];
            drawn += meshes[i]->draw(shader, pass == AlphaPass::Masked,
                                     ranges.subspan(cut.first, cut.count));
        }
    }
    setCulling(culling, true);
    return drawn;
}

size_t Model::renderMesh(
    const std::shared_ptr<gpu::Shader>& shader, const size_t index,
    const sponge::math::MeshCut                     cut,
    const std::span<const sponge::math::IndexRange> ranges) const {
    if (!vao) {
        return 0;
    }
    vao->bind();
    instanceBuffer->bindBase(instanceBinding);
    bool culling = true;
    setCulling(culling, !meshes[index]->isDoubleSided());
    const auto drawn = meshes[index]->draw(
        shader, false, ranges.subspan(cut.first, cut.count));
    setCulling(culling, true);
    return drawn;
}
}  // namespace sponge::render
