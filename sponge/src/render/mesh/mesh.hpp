#pragma once

#include "asset/format/modeldata.hpp"
#include "asset/format/vertex.hpp"
#include "gpu/shader.hpp"
#include "gpu/texture.hpp"
#include "math/clustercut.hpp"
#include "math/frustum.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace sponge::render {

using sponge::asset::MeshUVTransforms;
using sponge::asset::UVTransform;

// Which meshes a pass draws. A mesh is Opaque, Masked or Blended; All selects
// Opaque and Masked, since only the blended pass draws a Blended mesh. The
// depth-only passes draw Opaque and Masked with different programs, so a
// discard does not turn off early-Z for the opaque meshes.
enum class AlphaPass : uint8_t { All, Opaque, Masked, Blended };

class Mesh {
public:
    Mesh(std::vector<sponge::asset::PackedVertex>&& vertices,
         std::size_t numVertices, std::vector<uint32_t>&& indices,
         std::size_t                                  numIndices,
         std::vector<std::shared_ptr<gpu::Texture>>&& textures,
         std::shared_ptr<gpu::Texture>                normalTexture = nullptr,
         std::shared_ptr<gpu::Texture> occlusionTexture             = nullptr,
         std::shared_ptr<gpu::Texture> emissiveTexture              = nullptr,
         std::shared_ptr<gpu::Texture> metallicRoughnessTexture     = nullptr,
         std::shared_ptr<gpu::Texture> diffuseTransmissionTexture   = nullptr,
         float metallicFactor = 0.F, float roughnessFactor = .5F,
         float clearcoatFactor = 0.F, float clearcoatRoughnessFactor = 0.F,
         const glm::vec4&         diffuseTransmission = { 1.F, 1.F, 1.F, 0.F },
         const glm::vec4&         baseColorFactor     = glm::vec4(1.F),
         sponge::asset::AlphaMode alphaMode = sponge::asset::AlphaMode::Opaque,
         float alphaCutoff = 0.F, bool doubleSided = false,
         const MeshUVTransforms& uvTransforms   = {},
         const glm::vec3&        emissiveFactor = glm::vec3(0.F),
         float normalScale = 1.F, float occlusionStrength = 1.F,
         sponge::asset::Shading shading = sponge::asset::Shading::Lit);
    // Sets the material and draws this mesh's range of the model's shared
    // vertex and index buffers. The caller binds the model's VAO first. The
    // PBR program always gets its full material. Any other program gets only
    // the alpha test inputs, and only when alphaTest is set: the masked depth
    // prepass and shadow programs use it, so their discards match the PBR
    // pass. ranges are the clusters to draw, relative to this mesh. Empty
    // draws LOD0. Returns the number of indices drawn.
    size_t draw(const std::shared_ptr<gpu::Shader>&       shader,
                bool                                      alphaTest = false,
                std::span<const sponge::math::IndexRange> ranges    = {}) const;

    // Debug view: the PBR program colors each range by its cluster depth.
    // Render thread only.
    static void setLodTint(const bool enabled) {
        lodTint = enabled;
    }
    static bool getLodTint() {
        return lodTint;
    }

    bool isDoubleSided() const {
        return doubleSided;
    }

    // Opaque, Masked (glTF MASK with a cutoff) or Blended (glTF BLEND).
    AlphaPass alphaPass() const {
        if (alphaMode == sponge::asset::AlphaMode::Blend) {
            return AlphaPass::Blended;
        }
        return alphaMode == sponge::asset::AlphaMode::Mask &&
                       alphaCutoff > 0.F ?
                   AlphaPass::Masked :
                   AlphaPass::Opaque;
    }

    // True if a pass that selects `selected` draws this mesh.
    bool drawnIn(const AlphaPass selected) const {
        if (selected == AlphaPass::All) {
            return alphaPass() != AlphaPass::Blended;
        }
        return alphaPass() == selected;
    }

    size_t getNumIndices() const {
        return numIndices;
    }
    size_t getNumVertices() const {
        return numVertices;
    }

    // The geometry Model packs into its shared buffers, then frees.
    std::span<const sponge::asset::PackedVertex> getVertices() const {
        return vertices;
    }
    std::span<const uint32_t> getIndices() const {
        return indices;
    }
    void freeGeometry() {
        std::vector<sponge::asset::PackedVertex>().swap(vertices);
        std::vector<uint32_t>().swap(indices);
        std::vector<sponge::asset::SkinVertex>().swap(skinVertices);
        std::vector<sponge::asset::MorphDelta>().swap(morphDeltas);
    }

    // Makes this mesh skinned: one entry for each vertex, which Model packs
    // into its skin buffer. Before Model packs it.
    void setSkin(std::vector<sponge::asset::SkinVertex>&& skin) {
        skinVertices = std::move(skin);
        skinned      = true;
    }
    bool isSkinned() const {
        return skinned;
    }
    std::span<const sponge::asset::SkinVertex> getSkinVertices() const {
        return skinVertices;
    }
    // Gives this mesh morph targets: the node whose weights the clips animate,
    // the weights at rest, and `targets` offsets for each vertex, which Model
    // packs into its morph buffer. Before Model packs it.
    void setMorph(const uint32_t node, const uint32_t targets,
                  const std::array<float, sponge::asset::maxMorphTargets>& rest,
                  std::vector<sponge::asset::MorphDelta>&& deltas) {
        morphNode    = node;
        morphTargets = targets;
        morphWeights = rest;
        morphDeltas  = std::move(deltas);
    }
    bool isMorphed() const {
        return morphNode.has_value();
    }
    uint32_t getMorphNode() const {
        return *morphNode;
    }
    uint32_t getMorphTargets() const {
        return morphTargets;
    }
    const std::array<float, sponge::asset::maxMorphTargets>&
        getMorphWeights() const {
        return morphWeights;
    }
    std::span<const sponge::asset::MorphDelta> getMorphDeltas() const {
        return morphDeltas;
    }
    // Grows the box a driven mesh is placed from by `pad` on every side, for
    // vertices that a morph target moves.
    void padLocalBounds(const glm::vec3& pad) {
        localBounds.min -= pad;
        localBounds.max += pad;
    }
    // Grows the bounds to hold `box`, which the skin moved some vertices to.
    void growBounds(const sponge::math::AABB& box) {
        bounds.min = glm::min(bounds.min, box.min);
        bounds.max = glm::max(bounds.max, box.max);
    }

    // Where Model put this mesh in its shared buffers: the vertex offset
    // added to every index, and the first index in elements.
    void setDrawRange(const int32_t vertexOffset, const uint32_t firstElement) {
        baseVertex = vertexOffset;
        firstIndex = firstElement;
    }
    // The cluster LOD hierarchy, in model space. Kept after freeGeometry():
    // the game reads it once to build its world-space copy.
    void setClusters(std::vector<sponge::asset::MeshCluster>&& meshClusters);
    std::span<const sponge::asset::MeshCluster> getClusters() const {
        return clusters;
    }
    // LOD0 is the first lod0IndexCount indices of this mesh's range.
    uint32_t getLod0IndexCount() const {
        return lod0IndexCount;
    }

    // Makes this mesh instanced: its vertices are in model space and it is
    // drawn once per matrix. The bounds become the union of the instances,
    // so culling treats the instances as one group. Before Model packs it.
    void                       setInstances(std::vector<glm::mat4>&& matrices);
    std::span<const glm::mat4> getInstances() const {
        return instances;
    }
    bool isInstanced() const {
        return instanced;
    }
    // The largest axis scale of any instance, for the group's LOD error.
    float getInstanceScale() const {
        return instanceScale;
    }
    // Where Model put this mesh's matrices in its instance buffer.
    void setInstanceRange(const uint32_t first, const uint32_t count) {
        firstInstance = first;
        instanceCount = count;
    }
    uint32_t getFirstInstance() const {
        return firstInstance;
    }
    // The animation node that moves this mesh. The mesh has one instance, its
    // matrix at rest.
    void setDriverNode(const uint32_t node) {
        driverNode = node;
    }
    std::optional<uint32_t> getDriverNode() const {
        return driverNode;
    }
    // Grows the bounds and the scale to hold the mesh placed by each of
    // `placements`, so culling keeps the mesh while it moves.
    void sweepInstances(std::span<const glm::mat4> placements);
    void freeInstances() {
        std::vector<glm::mat4>().swap(instances);
    }

    // Null until initShader() runs. Every Mesh calls it, so a scene with no
    // models has to call it itself. render thread only.
    static void initShader();

    static std::shared_ptr<gpu::Shader> getShader() {
        return defaultShader;
    }

    // Model-space AABB, computed once from the vertex positions at build
    // time.
    const sponge::math::AABB& getBounds() const {
        return bounds;
    }

private:
    std::vector<sponge::asset::PackedVertex>          vertices;
    std::vector<sponge::asset::SkinVertex>            skinVertices;
    bool                                              skinned = false;
    std::optional<uint32_t>                           morphNode;
    uint32_t                                          morphTargets = 0;
    std::array<float, sponge::asset::maxMorphTargets> morphWeights{};
    std::vector<sponge::asset::MorphDelta>            morphDeltas;
    std::vector<uint32_t>                             indices;
    size_t                                            numIndices  = 0;
    size_t                                            numVertices = 0;

    std::vector<sponge::asset::MeshCluster> clusters;
    uint32_t                                lod0IndexCount = 0;
    std::vector<glm::mat4>                  instances;
    uint32_t                                firstInstance = 0;
    uint32_t                                instanceCount = 1;
    bool                                    instanced     = false;
    float                                   instanceScale = 1.F;
    std::optional<uint32_t>                 driverNode;

    static constexpr std::string_view   shaderName = "mesh";
    static uint32_t                     meshProgramId;
    static inline bool                  lodTint = false;
    static std::shared_ptr<gpu::Shader> defaultShader;

    // The material uniforms draw() sets on every draw, found once.
    struct MaterialUniforms {
        using Handle = gpu::Shader::UniformHandle;
        // A texture transform is two uniforms: offset and scale, and the
        // (cos, sin) of the rotation.
        struct UVHandles {
            Handle transform;
            Handle rotation;
        };
        Handle    hasNoTexture;
        UVHandles albedoUV;
        Handle    hasNormalMap;
        UVHandles normalUV;
        Handle    hasAOMap;
        UVHandles occlusionUV;
        Handle    hasEmissiveMap;
        UVHandles emissiveUV;
        Handle    metallicFactor;
        Handle    roughnessFactor;
        Handle    clearcoatFactor;
        Handle    clearcoatRoughnessFactor;
        Handle    baseColorFactor;
        Handle    alphaCutoff;
        Handle    diffuseTransmission;
        Handle    emissiveFactor;
        Handle    normalScale;
        Handle    occlusionStrength;
        Handle    unlit;
        Handle    alphaBlend;
        Handle    hasDiffuseTransmissionMap;
        UVHandles diffuseTransmissionUV;
        Handle    hasMetallicRoughnessMap;
        UVHandles metallicRoughnessUV;
        Handle    lodLevel;
    };
    static MaterialUniforms materialUniforms;

    int32_t  baseVertex = 0;
    uint32_t firstIndex = 0;

    std::vector<std::shared_ptr<gpu::Texture>> textures;
    std::shared_ptr<gpu::Texture>              normalTexture;
    std::shared_ptr<gpu::Texture>              occlusionTexture;
    std::shared_ptr<gpu::Texture>              emissiveTexture;
    std::shared_ptr<gpu::Texture>              metallicRoughnessTexture;
    std::shared_ptr<gpu::Texture>              diffuseTransmissionTexture;
    float                                      metallicFactor;
    float                                      roughnessFactor;
    float                                      clearcoatFactor;
    float                                      clearcoatRoughnessFactor;
    glm::vec4                                  diffuseTransmission;
    glm::vec3                                  emissiveFactor;
    float                                      normalScale;
    float                                      occlusionStrength;
    glm::vec4                                  baseColorFactor;
    sponge::asset::AlphaMode                   alphaMode;
    float                                      alphaCutoff;
    bool                                       doubleSided;
    sponge::asset::Shading                     shading;
    MeshUVTransforms                           uvTransforms;
    sponge::math::AABB                         bounds;
    // The vertex bounds, before any instance moves them.
    sponge::math::AABB localBounds;
};

}  // namespace sponge::render
