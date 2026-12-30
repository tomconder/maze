#pragma once

#include "asset/format/vertex.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace sponge::asset {

// glTF sampler wrap mode. The values are the format's WRAP_* constants.
enum class Wrap : uint8_t { Repeat, MirroredRepeat, ClampToEdge };

// How a mesh samples one texture. KHR_texture_transform:
// translate(offset) * rotate(rotation) * scale(scale), rotation in radians.
struct UVTransform {
    glm::vec2 offset{ 0.F, 0.F };
    glm::vec2 scale{ 1.F, 1.F };
    float     rotation{ 0.F };
    Wrap      wrapS{ Wrap::Repeat };
    Wrap      wrapT{ Wrap::Repeat };
};

struct MeshUVTransforms {
    UVTransform albedo;
    UVTransform normal;
    UVTransform occlusion;
    UVTransform emissive;
    UVTransform metallicRoughness;
    UVTransform diffuseTransmission;
};

// A CPU-side texture, no GPU object yet: a whole KTX2 file from a baked
// .spnga. Safe to build on any thread.
struct ParsedImage {
    std::string          name;
    std::vector<uint8_t> ktx2;
};

// glTF alphaMode. Mask discards below ParsedMesh::alphaCutoff. glTF BLEND
// is baked as Opaque.
enum class AlphaMode : uint32_t { Opaque, Mask, Blend };

// Lit is the PBR model. Unlit (KHR_materials_unlit) draws the base color
// as it is.
enum class Shading : uint32_t { Lit, Unlit };

// A sphere and the simplification error inside it, in model units. The
// error is how far the simplified surface can be from LOD0.
struct ClusterBounds {
    glm::vec3 center{ 0.F };
    float     radius{ 0.F };
    float     error{ 0.F };

    bool operator==(const ClusterBounds&) const = default;
};

// One cluster (up to 128 triangles) of a mesh's cluster LOD hierarchy: a
// range of ParsedMesh::indices. A view draws a cluster when its error test
// passes for self and fails for parent. self.error is 0 for a LOD0
// cluster. parent.error is FLT_MAX for a cluster that has no coarser
// version.
struct MeshCluster {
    uint32_t      firstIndex{ 0 };
    uint32_t      indexCount{ 0 };
    uint32_t      depth{ 0 };  // 0 is LOD0
    ClusterBounds self;
    ClusterBounds parent;

    bool operator==(const MeshCluster&) const = default;
};

// One mesh primitive's worth of CPU-parsed data: vertices/indices plus its
// material images, as indices into ModelData::images.
struct ParsedMesh {
    std::vector<PackedVertex> packedVertices;
    std::vector<uint32_t>     indices;
    // The cluster LOD hierarchy over indices. The LOD0 clusters come first,
    // so indices starts with all of LOD0. Empty means one LOD0 range over all
    // of indices.
    std::vector<MeshCluster> clusters;
    // Empty: the vertices are in world space and the mesh is drawn once.
    // Otherwise they are in model space, drawn once per matrix.
    std::vector<glm::mat4> instances;
    // The ModelAnimation node that moves this mesh. The mesh has one
    // instance, its matrix at rest, and the vertices are in node space.
    std::optional<uint32_t> driverNode;
    // One per packedVertices entry, or empty for a mesh no joint moves. The
    // vertices are in the space the joints work in, the mesh has no instances,
    // and the model's joints place it.
    std::vector<SkinVertex> skinVertices;
    // The ModelAnimation node whose weights the clips animate, for a mesh with
    // morph targets. morphDeltas has morphTargets entries for each vertex, in
    // the space the vertices are in. morphWeights are the weights at rest.
    std::optional<uint32_t>            morphNode;
    uint32_t                           morphTargets{ 0 };
    std::array<float, maxMorphTargets> morphWeights{};
    std::vector<MorphDelta>            morphDeltas;
    std::optional<uint32_t>            albedo;
    std::optional<uint32_t>            normal;
    std::optional<uint32_t>            occlusion;
    std::optional<uint32_t>            emissive;
    std::optional<uint32_t>            metallicRoughness;
    // KHR_materials_diffuse_transmission strength map; its alpha scales the
    // factor below.
    std::optional<uint32_t> diffuseTransmissionMap;
    // glTF baseColorFactor, linear, multiplied into the albedo texture. Its
    // alpha scales the albedo alpha for the MASK test below. Without a
    // texture it is the albedo.
    glm::vec4 baseColorFactor{ 1.F };
    float     metallicFactor{ 0.F };
    float     roughnessFactor{ .5F };
    // glTF alphaMode. alphaCutoff only means something for Mask: a fragment
    // whose albedo alpha is below it is discarded. It is 0 for the other
    // modes.
    AlphaMode alphaMode{ AlphaMode::Opaque };
    float     alphaCutoff{ 0.F };
    // glTF doubleSided: both faces are drawn, and the normal of a back face is
    // flipped.
    bool    doubleSided{ false };
    Shading shading{ Shading::Lit };
    // KHR_materials_clearcoat factors; both default to 0 (no coat). The coat
    // textures are not carried.
    float clearcoatFactor{ 0.F };
    float clearcoatRoughnessFactor{ 0.F };
    // KHR_materials_diffuse_transmission: rgb = color, w = factor. A factor of
    // 0 means opaque. The color texture is not carried.
    glm::vec4 diffuseTransmission{ 1.F, 1.F, 1.F, 0.F };
    // glTF emissiveFactor times KHR_materials_emissive_strength, linear. It
    // scales the emissive texture, or is the emission with none.
    glm::vec3 emissiveFactor{ 0.F };
    // glTF normalTexture.scale: scales the xy of a tangent space normal.
    float normalScale{ 1.F };
    // glTF occlusionTexture.strength: how far the occlusion texture darkens.
    float            occlusionStrength{ 1.F };
    MeshUVTransforms uvTransforms;
};

// What a named point of a model marks.
enum class PointKind : uint32_t { Spawn, Trigger };

// An empty glTF node the author marked as a spawn point or a trigger.
struct ModelPoint {
    PointKind   kind{ PointKind::Spawn };
    std::string name;
    glm::mat4   world{ 1.F };
};

// What a KHR_lights_punctual light shines like.
enum class LightKind : uint32_t { Point, Spot };

// A point or spot light of the glTF file. Intensity is in candela and range is
// in world units, both as the file gives them. A range of 0 means the file
// sets none. A spot light shines along the -Z axis of `world`, and its cone
// angles are in radians.
struct ModelLight {
    LightKind kind{ LightKind::Point };
    glm::vec3 color{ 1.F };
    float     intensity{ 1.F };
    float     range{ 0.F };
    float     innerConeAngle{ 0.F };
    float     outerConeAngle{ 0.F };
    glm::mat4 world{ 1.F };
};

// What a model has besides meshes, in model space.
struct ModelWorld {
    // The `_col` meshes as one triangle list. Empty when the model has none.
    std::vector<glm::vec3>  collisionPositions;
    std::vector<uint32_t>   collisionIndices;
    std::vector<ModelPoint> points;
    std::vector<ModelLight> lights;
};

// A glTF node of an animated model, with the transform it has at rest.
struct ModelNode {
    // Index into ModelAnimation::nodes, or -1 for a root.
    int32_t   parent{ -1 };
    glm::vec3 translation{ 0.F };
    glm::quat rotation{ 1.F, 0.F, 0.F, 0.F };
    glm::vec3 scale{ 1.F };
};

// The node property a channel drives.
enum class ChannelPath : uint32_t { Translation, Rotation, Scale, Weights };

// How a channel goes between keys. A cubic spline has three values per key:
// the in tangent, the value and the out tangent.
enum class Interpolation : uint32_t { Step, Linear, CubicSpline };

// One property of one node over time. times has one entry per key. values has
// `width` floats per key, three times that for a cubic spline: 3 for a
// translation or a scale, 4 (x y z w) for a rotation, and for weights one for
// each morph target of the mesh of the node.
struct AnimationChannel {
    uint32_t           node{ 0 };
    ChannelPath        path{ ChannelPath::Translation };
    Interpolation      interpolation{ Interpolation::Linear };
    uint32_t           width{ 3 };
    std::vector<float> times;
    std::vector<float> values;
};

// A clip: channels that play together, for `duration` seconds.
struct AnimationClip {
    std::string                   name;
    float                         duration{ 0.F };
    std::vector<AnimationChannel> channels;
};

// A joint of a skin: the node that moves it, and the matrix that carries a
// point from the space of the mesh to the space of the joint at rest.
struct ModelJoint {
    uint32_t  node{ 0 };
    glm::mat4 inverseBind{ 1.F };
};

// The nodes, clips and joints of a model that has animations or skins. Empty
// for a model with neither. The joints of all the skins are in one list, and
// SkinVertex::joints index it.
struct ModelAnimation {
    std::vector<ModelNode>     nodes;
    std::vector<AnimationClip> clips;
    std::vector<ModelJoint>    joints;
};

// CPU-only parse result for a whole model. Model::buildMesh() turns it into
// GPU objects on the render thread. Materials share images, so each image is
// held once and meshes refer to it by index: sponza has 307 texture slots over
// 69 images.
struct ModelData {
    std::vector<ParsedImage> images;
    std::vector<ParsedMesh>  meshes;
    ModelWorld               world;
    ModelAnimation           animation;
};

}  // namespace sponge::asset
