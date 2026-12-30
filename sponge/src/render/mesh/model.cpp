#include "render/mesh/model.hpp"

#include "asset/assetfiles.hpp"
#include "asset/format/assetformat.hpp"
#include "debug/profiler.hpp"
#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"
#include "gpu/debug/gpuprofiler.hpp"
#include "logging/log.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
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

// Binding of the instance matrices in the mesh vertex shaders, of the skin
// data and of the morph data.
constexpr uint32_t instanceBinding = 11;
constexpr uint32_t skinBinding     = 16;
constexpr uint32_t morphBinding    = 17;

// The weights of a set fill the first column of a matrix.
static_assert(sponge::asset::maxMorphTargets == 4);

// The weight of a joint in SkinVertex::weights: one byte each.
constexpr uint32_t weightBits = 8;
constexpr uint32_t weightMask = 0xFF;
constexpr uint32_t jointBits  = 16;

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

namespace {
// The skin buffer entry of each vertex of `mesh`, after the ones in `skin`:
// two joints in each of the first two words, the four weights in the third.
// A mesh no joint moves has entries of zero: no weight leaves a vertex where
// its instance matrix puts it.
void appendSkin(const Mesh& mesh, std::vector<glm::uvec4>& skin) {
    if (!mesh.isSkinned()) {
        skin.insert(skin.end(), mesh.getNumVertices(), glm::uvec4(0U));
        return;
    }
    for (const auto& vertex : mesh.getSkinVertices()) {
        skin.emplace_back(
            vertex.joints[0] | (uint32_t{ vertex.joints[1] } << jointBits),
            vertex.joints[2] | (uint32_t{ vertex.joints[3] } << jointBits),
            vertex.weights, 0U);
    }
}

// The morph buffer block of each vertex of `mesh`, `stride` entries, after the
// ones in `morph`: 1 + the index of the set of weights, then the position and
// the normal offset of each target. A mesh with no targets has blocks of zero:
// no weights leave a vertex where it is.
void appendMorph(const Mesh& mesh, const uint32_t set, const size_t stride,
                 std::vector<glm::vec4>& morph) {
    if (!mesh.isMorphed()) {
        morph.insert(morph.end(), mesh.getNumVertices() * stride,
                     glm::vec4(0.F));
        return;
    }
    const auto targets = mesh.getMorphTargets();
    const auto deltas  = mesh.getMorphDeltas();
    for (size_t vertex = 0; vertex < mesh.getNumVertices(); vertex++) {
        const auto first = morph.size();
        morph.emplace_back(static_cast<float>(set + 1), 0.F, 0.F, 0.F);
        for (uint32_t target = 0; target < targets; target++) {
            const auto& delta = deltas[(vertex * targets) + target];
            morph.emplace_back(delta.position, 0.F);
            morph.emplace_back(delta.normal, 0.F);
        }
        morph.resize(first + stride, glm::vec4(0.F));
    }
}

// How far the targets of `mesh` can move a vertex along each axis: for each
// target the largest offset, times the largest weight it is given.
glm::vec3 morphPadding(
    const Mesh&                                              mesh,
    const std::array<float, sponge::asset::maxMorphTargets>& weightBound) {
    const auto targets = mesh.getMorphTargets();
    const auto deltas  = mesh.getMorphDeltas();
    glm::vec3  pad(0.F);
    for (uint32_t target = 0; target < targets; target++) {
        glm::vec3 reach(0.F);
        for (size_t vertex = 0; vertex < mesh.getNumVertices(); vertex++) {
            reach = glm::max(
                reach, glm::abs(deltas[(vertex * targets) + target].position));
        }
        const auto weight = std::max(std::abs(mesh.getMorphWeights()[target]),
                                     weightBound[target]);
        pad += reach * weight;
    }
    return pad;
}

// The box around the vertices each joint of `mesh` has a weight on, by joint,
// grown by `pad` on every side.
std::vector<std::pair<uint32_t, sponge::math::AABB>>
    jointBoxes(const Mesh& mesh, const glm::vec3& pad) {
    std::map<uint32_t, sponge::math::AABB> boxes;
    const auto                             vertices = mesh.getVertices();
    const auto                             skin     = mesh.getSkinVertices();
    for (size_t i = 0; i < skin.size(); i++) {
        for (size_t slot = 0; slot < skin[i].joints.size(); slot++) {
            if (((skin[i].weights >> (weightBits * slot)) & weightMask) == 0) {
                continue;
            }
            auto [box, added] =
                boxes.try_emplace(skin[i].joints[slot],
                                  sponge::math::AABB{ vertices[i].position,
                                                      vertices[i].position });
            if (!added) {
                box->second.min =
                    glm::min(box->second.min, vertices[i].position);
                box->second.max =
                    glm::max(box->second.max, vertices[i].position);
            }
        }
    }
    std::vector<std::pair<uint32_t, sponge::math::AABB>> grown(boxes.begin(),
                                                               boxes.end());
    for (auto& [joint, box] : grown) {
        box.min -= pad;
        box.max += pad;
    }
    return grown;
}
}  // namespace

Model::Model(std::vector<std::shared_ptr<Mesh>>&& builtMeshes,
             sponge::asset::ModelWorld            modelWorld,
             sponge::asset::ModelAnimation        modelAnimation) :
    world(std::move(modelWorld)) {
    for (const auto& mesh : builtMeshes) {
        numIndices += mesh->getNumIndices();
        numVertices += mesh->getNumVertices();
    }
    meshes = std::move(builtMeshes);
    if (!modelAnimation.nodes.empty()) {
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
    // The skin buffer: a header, then one entry for each vertex. Only a model
    // that has a skinned mesh gets one.
    const bool skinned = animator && animator->jointCount() > 0 &&
                         std::ranges::any_of(meshes, [](const auto& mesh) {
                             return mesh->isSkinned();
                         });
    std::vector<glm::uvec4> skin;
    if (skinned) {
        skin.reserve(numVertices + 1);
        skin.emplace_back(0U);
    }
    // The morph buffer, the same way: a header, then a block of morphStride
    // entries for each vertex. Only a model that has a morphed mesh gets one.
    uint32_t morphTargets = 0;
    for (const auto& mesh : meshes) {
        if (animator && mesh->isMorphed()) {
            morphTargets = std::max(morphTargets, mesh->getMorphTargets());
        }
    }
    const bool   morphed     = morphTargets > 0;
    const size_t morphStride = 1 + (2 * static_cast<size_t>(morphTargets));
    const auto   morphSetOf  = [this](const Mesh& mesh) {
        const auto found =
            std::ranges::find(morphSets, mesh.getMorphNode(), &MorphSet::node);
        if (found != morphSets.end()) {
            return static_cast<uint32_t>(found - morphSets.begin());
        }
        morphSets.push_back({ .node    = mesh.getMorphNode(),
                              .targets = mesh.getMorphTargets(),
                              .rest    = mesh.getMorphWeights() });
        return static_cast<uint32_t>(morphSets.size() - 1);
    };
    std::vector<glm::vec4> morph;
    if (morphed) {
        morph.reserve(1 + (numVertices * morphStride));
        morph.emplace_back(0.F);
    }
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
        glm::vec3 pad(0.F);
        if (morphed) {
            if (mesh->isMorphed()) {
                pad = morphPadding(
                    *mesh, animator->morphWeightBound(mesh->getMorphNode()));
                mesh->padLocalBounds(pad);
            }
            appendMorph(*mesh, mesh->isMorphed() ? morphSetOf(*mesh) : 0U,
                        morphStride, morph);
        }
        if (skinned) {
            appendSkin(*mesh, skin);
            if (mesh->isSkinned() && !mesh->isInstanced()) {
                skinnedMeshes.push_back(
                    { .mesh = packed.size(), .boxes = jointBoxes(*mesh, pad) });
            }
        }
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

    if (skinned) {
        skinBuffer =
            std::make_unique<gpu::SSBO>(skin.size() * sizeof(glm::uvec4));
    }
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
    if (skinned) {
        jointFirst = static_cast<uint32_t>(matrices.size());
        jointCount = animator->jointCount();
        matrices.resize(matrices.size() + jointCount);
        animator->jointRest({ matrices.data() + jointFirst, jointCount });
        skin.front().x = jointFirst;
        skinBuffer->update(skin.data(), skin.size() * sizeof(glm::uvec4));
    }
    if (morphed) {
        morphFirst = static_cast<uint32_t>(matrices.size());
        matrices.resize(matrices.size() + morphSets.size(), glm::mat4(0.F));
        for (size_t i = 0; i < morphSets.size(); i++) {
            const auto& rest = morphSets[i].rest;
            matrices[morphFirst + i][0] =
                glm::vec4(rest[0], rest[1], rest[2], rest[3]);
        }
        morph.front() = glm::vec4(static_cast<float>(morphStride),
                                  static_cast<float>(morphFirst), 0.F, 0.F);
        morphBuffer =
            std::make_unique<gpu::SSBO>(morph.size() * sizeof(glm::vec4));
        morphBuffer->update(morph.data(), morph.size() * sizeof(glm::vec4));
    }
    matrixCount = static_cast<uint32_t>(matrices.size());
    if (!moving.empty() || skinned || morphed) {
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
    std::vector<glm::mat4> joints(jointCount);
    // Each joint moves the box of its vertices to where the joint is.
    const auto growSkinned = [this, &joints] {
        for (const auto& skinned : skinnedMeshes) {
            for (const auto& [joint, box] : skinned.boxes) {
                meshes[skinned.mesh]->growBounds(
                    sponge::math::transform(box, joints[joint]));
            }
        }
    };
    if (!skinnedMeshes.empty()) {
        animator->jointRest(joints);
        growSkinned();
    }

    for (uint32_t clip = 0; clip < animator->clipCount(); clip++) {
        const auto duration = animator->duration(clip);
        const auto samples  = std::clamp(
            static_cast<uint32_t>(std::ceil(duration / sweepStep)) + 1U, 2U,
            maxSweepSamples);
        for (uint32_t sample = 0; sample < samples; sample++) {
            const auto time = duration * static_cast<float>(sample) /
                              static_cast<float>(samples - 1);
            if (!moving.empty()) {
                animator->pose(clip, time, movingNodes, poses);
                for (size_t i = 0; i < moving.size(); i++) {
                    const glm::mat4 placed = poses[i] * moving[i].rest;
                    meshes[moving[i].mesh]->sweepInstances({ &placed, 1 });
                }
            }
            if (!skinnedMeshes.empty()) {
                animator->jointPose(clip, time, joints);
                growSkinned();
            }
        }
    }
}

void Model::poseAt(const uint32_t clip, const float time) {
    if (matrixHistory.empty()) {
        return;
    }
    const auto current  = matrixHistory.begin();
    const auto previous = current + matrixCount;
    std::copy(current, previous, previous);
    if (!moving.empty()) {
        animator->pose(clip, time, movingNodes, poses);
        for (size_t i = 0; i < moving.size(); i++) {
            matrixHistory[moving[i].slot] = poses[i] * moving[i].rest;
        }
    }
    if (jointCount > 0) {
        animator->jointPose(clip, time,
                            { matrixHistory.data() + jointFirst, jointCount });
    }
    for (size_t i = 0; i < morphSets.size(); i++) {
        auto weights = morphSets[i].rest;
        animator->morphWeights(clip, time, morphSets[i].node,
                               { weights.data(), morphSets[i].targets });
        matrixHistory[morphFirst + i][0] =
            glm::vec4(weights[0], weights[1], weights[2], weights[3]);
    }
    poseMoved = !std::equal(current, previous, previous);
}

void Model::uploadPose() const {
    if (matrixHistory.empty()) {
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
    if (!parsedMesh.skinVertices.empty()) {
        mesh->setSkin(std::move(parsedMesh.skinVertices));
    }
    if (parsedMesh.morphNode) {
        mesh->setMorph(*parsedMesh.morphNode, parsedMesh.morphTargets,
                       parsedMesh.morphWeights,
                       std::move(parsedMesh.morphDeltas));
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

void Model::bindBuffers() const {
    instanceBuffer->bindBase(instanceBinding);
    // The binding keeps the buffer of the model drawn last, so a model with no
    // skin has to clear it.
    if (skinBuffer) {
        skinBuffer->bindBase(skinBinding);
    } else {
        gpu::SSBO::unbind(skinBinding);
    }
    if (morphBuffer) {
        morphBuffer->bindBase(morphBinding);
    } else {
        gpu::SSBO::unbind(morphBinding);
    }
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
    bindBuffers();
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
    bindBuffers();
    bool culling = true;
    setCulling(culling, !meshes[index]->isDoubleSided());
    const auto drawn = meshes[index]->draw(
        shader, false, ranges.subspan(cut.first, cut.count));
    setCulling(culling, true);
    return drawn;
}
}  // namespace sponge::render
