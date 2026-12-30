#pragma once

#include "asset/format/modeldata.hpp"
#include "gpu/indexbuffer.hpp"
#include "gpu/ssbo.hpp"
#include "gpu/texture.hpp"
#include "gpu/vertexarray.hpp"
#include "gpu/vertexbuffer.hpp"
#include "math/frustum.hpp"
#include "render/mesh/animator.hpp"
#include "render/mesh/mesh.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sponge::render {

using sponge::asset::ModelData;
using sponge::asset::ParsedImage;
using sponge::asset::ParsedMesh;

struct ModelCreateInfo {
    std::string name;
    // An asset name, relative to the asset root.
    std::string path;
    // Not empty: every mesh is drawn once per matrix, placed by it on top of
    // its own instances. The name must tell the model apart from one loaded
    // without them.
    std::vector<glm::mat4> instances;
};

class Model {
public:
    // Assembles a model from meshes already built (via buildMesh(), e.g. over
    // several frames on the render thread). Must be called on the render
    // thread.
    explicit Model(std::vector<std::shared_ptr<Mesh>>&& builtMeshes,
                   sponge::asset::ModelWorld            world     = {},
                   sponge::asset::ModelAnimation        animation = {});

    // CPU-only parse, no GPU/AssetManager touch — safe on any thread.
    static ModelData parse(const ModelCreateInfo& createInfo);

    // Structural mesh count without decoding data, for progress-bar sizing.
    static std::size_t countMeshes(const ModelCreateInfo& createInfo);

    // Builds one mesh's GPU objects from CPU-parsed data. Render thread only —
    // exposed so a caller can spread a many-mesh model's upload across frames.
    // images is the ModelData::images the mesh's indices point into.
    static std::shared_ptr<Mesh> buildMesh(ParsedMesh&& parsedMesh,
                                           std::span<const ParsedImage> images);
    static std::shared_ptr<gpu::Texture>
        buildTexture(std::optional<uint32_t>           image,
                     std::span<const ParsedImage>      images,
                     const sponge::asset::UVTransform& sampling);

    size_t render(const std::shared_ptr<gpu::Shader>& shader,
                  AlphaPass pass = AlphaPass::All) const;

    // Renders only the meshes flagged visible (nonzero), same index order as
    // getMeshBounds(). An empty span renders every mesh, same as the
    // overload above — the shadow pass uses that: it needs the light
    // frustum, not the camera one this mask is built from.
    // meshCuts[m] is the slice of ranges that mesh m draws; an empty
    // meshCuts, or a slice of 0 ranges, draws LOD0.
    // pass selects the opaque or the masked meshes. Masked meshes pass their
    // alpha test inputs to a non-PBR shader (see Mesh::draw).
    // Returns the number of indices drawn.
    size_t render(const std::shared_ptr<gpu::Shader>&    shader,
                  std::span<const uint8_t>               meshVisible,
                  AlphaPass                              pass = AlphaPass::All,
                  std::span<const sponge::math::MeshCut> meshCuts  = {},
                  std::span<const sponge::math::IndexRange> ranges = {}) const;

    // Draws one mesh with the PBR program, whatever its alpha mode, and
    // draws LOD0 unless `ranges` has the clusters of `cut`. The blended pass
    // uses it: it draws meshes of several models in one back-to-front order.
    size_t renderMesh(const std::shared_ptr<gpu::Shader>& shader, size_t index,
                      sponge::math::MeshCut                     cut,
                      std::span<const sponge::math::IndexRange> ranges) const;

    bool hasMaskedMeshes() const {
        return maskedMeshes;
    }
    bool hasBlendedMeshes() const {
        return blendedMeshes;
    }
    bool meshBlended(const size_t index) const {
        return meshes[index]->alphaPass() == AlphaPass::Blended;
    }
    size_t getNumIndices() const {
        return numIndices;
    }
    size_t getNumVertices() const {
        return numVertices;
    }

    size_t getMeshCount() const {
        return meshes.size();
    }

    // The collision mesh and the named points of the model file.
    const sponge::asset::ModelWorld& getWorld() const {
        return world;
    }

    // Node animation and skinning. A model with no nodes has no animator, and
    // every mesh is still. All the objects that draw the model share one pose.
    // A skinned model stands in its rest pose until the first poseAt().
    std::optional<uint32_t> findClip(const std::string_view name) const {
        return animator ? animator->findClip(name) : std::nullopt;
    }
    float clipDuration(const uint32_t clip) const {
        return animator->duration(clip);
    }
    // Poses the moving meshes and the joints at `time` seconds into `clip`,
    // and keeps the pose the last call made as the previous one. CPU only;
    // call uploadPose() on the render thread to send both to the GPU.
    void poseAt(uint32_t clip, float time);
    void uploadPose() const;
    // True when the last poseAt() moved a mesh.
    bool moved() const {
        return poseMoved;
    }
    // Where the matrices of the previous pose start in the instance buffer,
    // counted from the matrices of the current pose, for the velocity of a
    // moving or skinned mesh. 0 for a model that does not move: both are the
    // same.
    uint32_t previousOffset() const {
        return matrixHistory.empty() ? 0 : matrixCount;
    }
    // A moving or skinned mesh keeps LOD0: its clusters are placed for the
    // pose at rest.
    bool meshAnimated(const size_t index) const {
        return meshes[index]->getDriverNode().has_value() ||
               meshes[index]->isSkinned() || meshes[index]->isMorphed();
    }

    // Instanced meshes: the group bounds are the union of the instances, and
    // the scale is the largest instance scale. Not instanced: scale 1.
    bool meshInstanced(const size_t index) const {
        return meshes[index]->isInstanced();
    }
    float meshInstanceScale(const size_t index) const {
        return meshes[index]->getInstanceScale();
    }

    // Model-space; the caller transforms by its own model matrix.
    const sponge::math::AABB& getMeshBounds(size_t index) const {
        return meshes[index]->getBounds();
    }

    // Model-space cluster table of one mesh.
    std::span<const sponge::asset::MeshCluster>
        getMeshClusters(const size_t index) const {
        return meshes[index]->getClusters();
    }
    uint32_t getMeshLod0IndexCount(const size_t index) const {
        return meshes[index]->getLod0IndexCount();
    }

protected:
    std::vector<std::shared_ptr<Mesh>> meshes;

private:
    // Packs every mesh's vertices and indices into one buffer pair and one
    // VAO, so drawing the model binds a VAO once, not once per mesh. Frees
    // the meshes' CPU copies.
    void packMeshes();

    // Binds the instance buffer, the skin buffer and the morph buffer for a
    // draw.
    void bindBuffers() const;

    std::unique_ptr<gpu::VertexBuffer> vbo;
    std::unique_ptr<gpu::IndexBuffer>  ebo;
    std::unique_ptr<gpu::VertexArray>  vao;
    // The model matrix of every instance of every mesh, after one identity
    // matrix that the meshes with no instances draw with, then the matrix of
    // every joint, then one matrix for each set of morph weights.
    std::unique_ptr<gpu::SSBO> instanceBuffer;
    // For a skinned model: the buffer the vertex shaders read the joints and
    // weights of a vertex from, by vertex index, after a header that tells
    // where the joint matrices start in the instance buffer. Null for a model
    // no joint moves.
    std::unique_ptr<gpu::SSBO> skinBuffer;
    // For a model with morph targets: the buffer the vertex shaders read the
    // offsets of each target of a vertex from, by vertex index, after a header
    // that tells the block size and where the weights start in the instance
    // buffer. Null for a model with none.
    std::unique_ptr<gpu::SSBO> morphBuffer;

    // Grows the bounds of each moving or skinned mesh over every pose of every
    // clip.
    void sweepMovingBounds();

    // A mesh that a node moves: where its matrix sits in the buffer, and the
    // matrix at rest.
    struct Moving {
        size_t    mesh = 0;
        uint32_t  node = 0;
        uint32_t  slot = 0;
        glm::mat4 rest{ 1.F };
    };
    // A skinned mesh, and the box around the vertices that each of its joints
    // moves, before the joint moves them.
    struct Skinned {
        size_t                                       mesh = 0;
        std::vector<std::pair<uint32_t, math::AABB>> boxes;
    };
    // A set of morph weights: one matrix in the instance buffer after the
    // joints, whose first column holds them. Every mesh of the node shares it.
    struct MorphSet {
        uint32_t                                          node    = 0;
        uint32_t                                          targets = 0;
        std::array<float, sponge::asset::maxMorphTargets> rest{};
    };
    std::unique_ptr<Animator> animator;
    std::vector<Skinned>      skinnedMeshes;
    // Where the joint matrices start in the instance buffer, and how many.
    uint32_t jointFirst = 0;
    uint32_t jointCount = 0;
    // Where the weight matrices start in the instance buffer.
    uint32_t               morphFirst = 0;
    std::vector<MorphSet>  morphSets;
    std::vector<Moving>    moving;
    std::vector<uint32_t>  movingNodes;
    std::vector<glm::mat4> poses;
    // When the model moves, the instance buffer holds the matrices, the joints
    // and the weights of the current pose and, after them, those of the
    // previous pose.
    // matrixCount is the length of one pose.
    std::vector<glm::mat4> matrixHistory;
    uint32_t               matrixCount = 0;
    bool                   poseMoved   = false;

    sponge::asset::ModelWorld world;

    size_t numIndices    = 0;
    size_t numVertices   = 0;
    bool   maskedMeshes  = false;
    bool   blendedMeshes = false;
};

}  // namespace sponge::render
