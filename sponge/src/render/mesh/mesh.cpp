#include "render/mesh/mesh.hpp"

#include "debug/profiler.hpp"
#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"

#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
// Texture units; 0/1 are reserved for albedo/shadow map, bound elsewhere.
constexpr uint8_t normalTextureUnit            = 6;
constexpr uint8_t occlusionTextureUnit         = 7;
constexpr uint8_t emissiveTextureUnit          = 8;
constexpr uint8_t metallicRoughnessTextureUnit = 9;
// 10 to 13 are the SSAO, scene copy, probe and depth units mazelayer binds.
constexpr uint8_t diffuseTransmissionTextureUnit = 14;

// The shader takes (cos, sin) of the rotation, so it needs no trigonometry.
glm::vec2 rotationVector(const sponge::asset::UVTransform& uv) {
    return { std::cos(uv.rotation), std::sin(uv.rotation) };
}
}  // namespace

namespace sponge::render {
using gpu::AssetManager;
using gpu::Shader;
using sponge::asset::PackedVertex;

uint32_t Mesh::meshProgramId = 0;

std::shared_ptr<Shader> Mesh::defaultShader;

Mesh::MaterialUniforms Mesh::materialUniforms;

Mesh::Mesh(std::vector<PackedVertex>&& vertices, const std::size_t numVertices,
           std::vector<uint32_t>&& indices, const std::size_t numIndices,
           std::vector<std::shared_ptr<gpu::Texture>>&& textures,
           std::shared_ptr<gpu::Texture>                normalTexture,
           std::shared_ptr<gpu::Texture>                occlusionTexture,
           std::shared_ptr<gpu::Texture>                emissiveTexture,
           std::shared_ptr<gpu::Texture> metallicRoughnessTexture,
           std::shared_ptr<gpu::Texture> diffuseTransmissionTexture,
           const float metallicFactor, const float roughnessFactor,
           const float clearcoatFactor, const float clearcoatRoughnessFactor,
           const glm::vec4&               diffuseTransmission,
           const glm::vec4&               baseColorFactor,
           const sponge::asset::AlphaMode alphaMode, const float alphaCutoff,
           const bool doubleSided, const MeshUVTransforms& uvTransforms,
           const glm::vec3& emissiveFactor, const float normalScale,
           const float                  occlusionStrength,
           const sponge::asset::Shading shading) :
    textures(std::move(textures)),
    normalTexture(std::move(normalTexture)),
    occlusionTexture(std::move(occlusionTexture)),
    emissiveTexture(std::move(emissiveTexture)),
    metallicRoughnessTexture(std::move(metallicRoughnessTexture)),
    diffuseTransmissionTexture(std::move(diffuseTransmissionTexture)),
    metallicFactor(metallicFactor),
    roughnessFactor(roughnessFactor),
    clearcoatFactor(clearcoatFactor),
    clearcoatRoughnessFactor(clearcoatRoughnessFactor),
    diffuseTransmission(diffuseTransmission),
    emissiveFactor(emissiveFactor),
    normalScale(normalScale),
    occlusionStrength(occlusionStrength),
    baseColorFactor(baseColorFactor),
    alphaMode(alphaMode),
    alphaCutoff(alphaCutoff),
    doubleSided(doubleSided),
    shading(shading),
    uvTransforms(uvTransforms) {
    this->indices     = std::move(indices);
    this->numIndices  = numIndices;
    this->vertices    = std::move(vertices);
    this->numVertices = numVertices;

    glm::vec3 boundsMin(std::numeric_limits<float>::max());
    glm::vec3 boundsMax(std::numeric_limits<float>::lowest());
    for (const auto& vertex : this->vertices) {
        boundsMin = glm::min(boundsMin, vertex.position);
        boundsMax = glm::max(boundsMax, vertex.position);
    }
    bounds         = { boundsMin, boundsMax };
    localBounds    = bounds;
    lod0IndexCount = static_cast<uint32_t>(numIndices);

    initShader();
}

void Mesh::setInstances(std::vector<glm::mat4>&& matrices) {
    instances     = std::move(matrices);
    instanceCount = static_cast<uint32_t>(instances.size());
    instanced     = true;

    const auto& local = localBounds;
    bounds            = { glm::vec3(std::numeric_limits<float>::max()),
                          glm::vec3(std::numeric_limits<float>::lowest()) };
    instanceScale     = 0.F;
    for (const auto& matrix : instances) {
        const auto placed = sponge::math::transform(local, matrix);
        bounds.min        = glm::min(bounds.min, placed.min);
        bounds.max        = glm::max(bounds.max, placed.max);
        instanceScale =
            std::max({ instanceScale, glm::length(glm::vec3(matrix[0])),
                       glm::length(glm::vec3(matrix[1])),
                       glm::length(glm::vec3(matrix[2])) });
    }
}

void Mesh::sweepInstances(const std::span<const glm::mat4> placements) {
    for (const auto& matrix : placements) {
        const auto placed = sponge::math::transform(localBounds, matrix);
        bounds.min        = glm::min(bounds.min, placed.min);
        bounds.max        = glm::max(bounds.max, placed.max);
        instanceScale =
            std::max({ instanceScale, glm::length(glm::vec3(matrix[0])),
                       glm::length(glm::vec3(matrix[1])),
                       glm::length(glm::vec3(matrix[2])) });
    }
}

void Mesh::initShader() {
    if (defaultShader) {
        return;
    }

    const auto shaderCreateInfo = gpu::ShaderCreateInfo{
        .name           = shaderName.data(),
        .vertexShader   = "pbr.vert",
        .fragmentShader = "pbr.frag",
    };
    defaultShader = AssetManager::createShader(shaderCreateInfo);
    meshProgramId = defaultShader->getId();
    const auto uv = [](const std::string_view texture) {
        return MaterialUniforms::UVHandles{
            .transform = defaultShader->findUniform(std::string(texture) +
                                                    "UVTransform"),
            .rotation =
                defaultShader->findUniform(std::string(texture) + "UVRotation"),
        };
    };
    materialUniforms = {
        .hasNoTexture    = defaultShader->findUniform("hasNoTexture"),
        .albedoUV        = uv("albedo"),
        .hasNormalMap    = defaultShader->findUniform("hasNormalMap"),
        .normalUV        = uv("normal"),
        .hasAOMap        = defaultShader->findUniform("hasAOMap"),
        .occlusionUV     = uv("occlusion"),
        .hasEmissiveMap  = defaultShader->findUniform("hasEmissiveMap"),
        .emissiveUV      = uv("emissive"),
        .metallicFactor  = defaultShader->findUniform("metallicFactor"),
        .roughnessFactor = defaultShader->findUniform("roughnessFactor"),
        .clearcoatFactor = defaultShader->findUniform("clearcoatFactor"),
        .clearcoatRoughnessFactor =
            defaultShader->findUniform("clearcoatRoughnessFactor"),
        .baseColorFactor = defaultShader->findUniform("baseColorFactor"),
        .alphaCutoff     = defaultShader->findUniform("alphaCutoff"),
        .diffuseTransmission =
            defaultShader->findUniform("diffuseTransmission"),
        .emissiveFactor    = defaultShader->findUniform("emissiveFactor"),
        .normalScale       = defaultShader->findUniform("normalScale"),
        .occlusionStrength = defaultShader->findUniform("occlusionStrength"),
        .unlit             = defaultShader->findUniform("unlit"),
        .alphaBlend        = defaultShader->findUniform("alphaBlend"),
        .hasDiffuseTransmissionMap =
            defaultShader->findUniform("hasDiffuseTransmissionMap"),
        .diffuseTransmissionUV = uv("diffuseTransmission"),
        .hasMetallicRoughnessMap =
            defaultShader->findUniform("hasMetallicRoughnessMap"),
        .metallicRoughnessUV = uv("metallicRoughness"),
        .lodLevel            = defaultShader->findUniform("lodLevel"),
    };
}

void Mesh::setClusters(std::vector<sponge::asset::MeshCluster>&& meshClusters) {
    clusters       = std::move(meshClusters);
    lod0IndexCount = 0;
    for (const auto& cluster : clusters) {
        lod0IndexCount += cluster.depth == 0 ? cluster.indexCount : 0;
    }
}

size_t
    Mesh::draw(const std::shared_ptr<Shader>& shader, const bool alphaTest,
               const std::span<const sponge::math::IndexRange> ranges) const {
    SPONGE_PROFILE;

    if (shader->getId() == meshProgramId) {
        shader->beginBatch();
        const auto& u    = materialUniforms;
        const auto setUV = [&shader](const MaterialUniforms::UVHandles& handles,
                                     const UVTransform&                 uv) {
            shader->setFloat4(handles.transform,
                              glm::vec4(uv.offset, uv.scale));
            shader->setFloat2(handles.rotation, rotationVector(uv));
        };

        const auto setMap =
            [&shader](const Shader::UniformHandle          has,
                      const std::shared_ptr<gpu::Texture>& texture,
                      const uint8_t                        unit) {
                shader->setBoolean(has, texture != nullptr);
                if (texture) {
                    texture->bind(unit);
                }
            };

        shader->setBoolean(u.hasNoTexture, textures.empty());
        if (!textures.empty()) {
            textures.at(0)->bind(0);
        }
        setUV(u.albedoUV, uvTransforms.albedo);

        setMap(u.hasNormalMap, normalTexture, normalTextureUnit);
        setUV(u.normalUV, uvTransforms.normal);

        setMap(u.hasAOMap, occlusionTexture, occlusionTextureUnit);
        setUV(u.occlusionUV, uvTransforms.occlusion);

        setMap(u.hasEmissiveMap, emissiveTexture, emissiveTextureUnit);
        setUV(u.emissiveUV, uvTransforms.emissive);

        shader->setFloat(u.metallicFactor, metallicFactor);
        shader->setFloat(u.roughnessFactor, roughnessFactor);
        shader->setFloat(u.clearcoatFactor, clearcoatFactor);
        shader->setFloat(u.clearcoatRoughnessFactor, clearcoatRoughnessFactor);
        shader->setFloat4(u.baseColorFactor, baseColorFactor);
        shader->setFloat(u.alphaCutoff, alphaCutoff);
        shader->setFloat4(u.diffuseTransmission, diffuseTransmission);
        shader->setFloat3(u.emissiveFactor, emissiveFactor);
        shader->setFloat(u.normalScale, normalScale);
        shader->setFloat(u.occlusionStrength, occlusionStrength);
        shader->setBoolean(u.unlit, shading == sponge::asset::Shading::Unlit);
        shader->setBoolean(u.alphaBlend, alphaPass() == AlphaPass::Blended);
        setMap(u.hasDiffuseTransmissionMap, diffuseTransmissionTexture,
               diffuseTransmissionTextureUnit);
        setUV(u.diffuseTransmissionUV, uvTransforms.diffuseTransmission);
        setMap(u.hasMetallicRoughnessMap, metallicRoughnessTexture,
               metallicRoughnessTextureUnit);
        setUV(u.metallicRoughnessUV, uvTransforms.metallicRoughness);
        shader->setInteger(u.lodLevel, lodTint ? 0 : -1);
        shader->endBatch();
    } else if (alphaTest) {
        // The same albedo sampler, UV transform and alpha as pbr.slang reads.
        shader->beginBatch();
        shader->setFloat("alphaCutoff", alphaCutoff);
        shader->setFloat("baseColorAlpha", baseColorFactor.a);
        shader->setBoolean("hasNoTexture", textures.empty());
        const auto& uv = uvTransforms.albedo;
        shader->setFloat4("albedoUVTransform", glm::vec4(uv.offset, uv.scale));
        shader->setFloat2("albedoUVRotation", rotationVector(uv));
        if (!textures.empty()) {
            textures.at(0)->bind(0);
        }
        shader->endBatch();
    }

    if (ranges.empty()) {
        gpu::drawIndexed({ .firstIndex    = firstIndex,
                           .indexCount    = lod0IndexCount,
                           .baseVertex    = baseVertex,
                           .instanceCount = instanceCount,
                           .firstInstance = firstInstance });
        return lod0IndexCount;
    }

    size_t drawn = 0;
    if (lodTint && shader->getId() == meshProgramId) {
        // One draw per range, so each gets its own color.
        for (const auto& range : ranges) {
            shader->setInteger(materialUniforms.lodLevel,
                               static_cast<int>(range.depth));
            gpu::drawIndexed({ .firstIndex    = firstIndex + range.firstIndex,
                               .indexCount    = range.indexCount,
                               .baseVertex    = baseVertex,
                               .instanceCount = instanceCount,
                               .firstInstance = firstInstance });
            drawn += range.indexCount;
        }
        return drawn;
    }

    // One call for the whole cut. Only the render thread draws, so the
    // scratch array is reused from draw to draw.
    thread_local std::vector<gpu::IndexRange> cut;
    cut.clear();
    for (const auto& range : ranges) {
        cut.push_back({ .firstIndex    = firstIndex + range.firstIndex,
                        .indexCount    = range.indexCount,
                        .baseVertex    = baseVertex,
                        .instanceCount = instanceCount,
                        .firstInstance = firstInstance });
        drawn += range.indexCount;
    }
    gpu::multiDrawIndexed(cut);
    return drawn;
}
}  // namespace sponge::render
