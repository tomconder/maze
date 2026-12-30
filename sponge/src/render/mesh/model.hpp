#pragma once

#include "asset/format/modeldata.hpp"
#include "gpu/indexbuffer.hpp"
#include "gpu/ssbo.hpp"
#include "gpu/texture.hpp"
#include "gpu/vertexarray.hpp"
#include "gpu/vertexbuffer.hpp"
#include "math/frustum.hpp"
#include "render/mesh/mesh.hpp"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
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
                   sponge::asset::ModelWorld            world = {});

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

    std::unique_ptr<gpu::VertexBuffer> vbo;
    std::unique_ptr<gpu::IndexBuffer>  ebo;
    std::unique_ptr<gpu::VertexArray>  vao;
    // The model matrix of every instance of every mesh, after one identity
    // matrix that the meshes with no instances draw with.
    std::unique_ptr<gpu::SSBO> instanceBuffer;

    sponge::asset::ModelWorld world;

    size_t numIndices    = 0;
    size_t numVertices   = 0;
    bool   maskedMeshes  = false;
    bool   blendedMeshes = false;
};

}  // namespace sponge::render
