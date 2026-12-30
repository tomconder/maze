#pragma once

#include "asset/format/assetlayout.generated.hpp"
#include "asset/format/modeldata.hpp"
#include "asset/format/vertex.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

// Baked model container (.spnga). Written by tools/yeschef, read by
// Model::parse(). One read of the whole file, then views over the buffer.
//
// The byte layout is defined in Rust, in tools/yeschef/format, and reaches
// this code as assetlayout.generated.hpp. Edit the Rust source, not that
// header. magic and version are the first two fields and stay at offsets 0
// and 8 forever, so any future revision can identify any file before trusting
// a single other byte. The runtime rejects a version mismatch rather than
// migrating, which is safe because baked files never ship independently of the
// executable.
namespace sponge::asset::model {

static_assert(std::endian::native == std::endian::little);

using Header         = layout::AssetHeader;
using MeshEntry      = layout::MeshEntry;
using TextureEntry   = layout::TextureEntry;
using PointEntry     = layout::PointEntry;
using LightEntry     = layout::LightEntry;
using NodeEntry      = layout::NodeEntry;
using AnimationEntry = layout::AnimationEntry;
using ChannelEntry   = layout::ChannelEntry;
using JointEntry     = layout::JointEntry;

// The magic is eight bytes rather than a packed integer in the file: the tag
// is five characters, and it reads as itself in a hex dump.
constexpr auto magic =
    std::bit_cast<std::array<uint8_t, 8>>(layout::ASSET_MAGIC);
constexpr uint32_t version      = layout::ASSET_VERSION;
constexpr size_t   textureSlots = layout::TEXTURE_SLOTS;

// write() and read() copy these types to and from the file as raw bytes, so
// each must match its twin in the generated header, field by field. glm types
// have no cbindgen form, which is why the twins exist.
static_assert(sizeof(PackedVertex) == sizeof(layout::PackedVertex));
static_assert(offsetof(PackedVertex, position) ==
              offsetof(layout::PackedVertex, position));
static_assert(offsetof(PackedVertex, texCoords) ==
              offsetof(layout::PackedVertex, texCoords));
static_assert(offsetof(PackedVertex, normal) ==
              offsetof(layout::PackedVertex, normal));
static_assert(offsetof(PackedVertex, tangent) ==
              offsetof(layout::PackedVertex, tangent));
static_assert(offsetof(PackedVertex, color) ==
              offsetof(layout::PackedVertex, color));

static_assert(sizeof(SkinVertex) == sizeof(layout::SkinVertex));
static_assert(offsetof(SkinVertex, joints) ==
              offsetof(layout::SkinVertex, joints));
static_assert(offsetof(SkinVertex, weights) ==
              offsetof(layout::SkinVertex, weights));

static_assert(sizeof(MorphDelta) == sizeof(layout::MorphDelta));
static_assert(offsetof(MorphDelta, position) ==
              offsetof(layout::MorphDelta, position));
static_assert(offsetof(MorphDelta, normal) ==
              offsetof(layout::MorphDelta, normal));
static_assert(maxMorphTargets == layout::MAX_MORPH_TARGETS);

static_assert(sizeof(ClusterBounds) == sizeof(layout::ClusterBounds));
static_assert(offsetof(ClusterBounds, center) ==
              offsetof(layout::ClusterBounds, center));
static_assert(offsetof(ClusterBounds, radius) ==
              offsetof(layout::ClusterBounds, radius));
static_assert(offsetof(ClusterBounds, error) ==
              offsetof(layout::ClusterBounds, error));

static_assert(sizeof(MeshCluster) == sizeof(layout::MeshCluster));
static_assert(offsetof(MeshCluster, firstIndex) ==
              offsetof(layout::MeshCluster, firstIndex));
static_assert(offsetof(MeshCluster, indexCount) ==
              offsetof(layout::MeshCluster, indexCount));
static_assert(offsetof(MeshCluster, depth) ==
              offsetof(layout::MeshCluster, depth));
static_assert(offsetof(MeshCluster, self) ==
              offsetof(layout::MeshCluster, bounds));
static_assert(offsetof(MeshCluster, parent) ==
              offsetof(layout::MeshCluster, parent));

static_assert(sizeof(UVTransform) == sizeof(layout::UvTransform));
static_assert(offsetof(UVTransform, offset) ==
              offsetof(layout::UvTransform, offset));
static_assert(offsetof(UVTransform, scale) ==
              offsetof(layout::UvTransform, scale));
static_assert(offsetof(UVTransform, rotation) ==
              offsetof(layout::UvTransform, rotation));
static_assert(offsetof(UVTransform, wrapS) ==
              offsetof(layout::UvTransform, wrapS));
static_assert(offsetof(UVTransform, wrapT) ==
              offsetof(layout::UvTransform, wrapT));
static_assert(static_cast<uint8_t>(Wrap::Repeat) == layout::WRAP_REPEAT);
static_assert(static_cast<uint8_t>(Wrap::MirroredRepeat) ==
              layout::WRAP_MIRRORED_REPEAT);
static_assert(static_cast<uint8_t>(Wrap::ClampToEdge) ==
              layout::WRAP_CLAMP_TO_EDGE);

static_assert(sizeof(MeshUVTransforms) == sizeof(layout::MeshUvTransforms));
static_assert(offsetof(MeshUVTransforms, albedo) ==
              offsetof(layout::MeshUvTransforms, albedo));
static_assert(offsetof(MeshUVTransforms, normal) ==
              offsetof(layout::MeshUvTransforms, normal));
static_assert(offsetof(MeshUVTransforms, occlusion) ==
              offsetof(layout::MeshUvTransforms, occlusion));
static_assert(offsetof(MeshUVTransforms, emissive) ==
              offsetof(layout::MeshUvTransforms, emissive));
static_assert(offsetof(MeshUVTransforms, metallicRoughness) ==
              offsetof(layout::MeshUvTransforms, metallicRoughness));
static_assert(offsetof(MeshUVTransforms, diffuseTransmission) ==
              offsetof(layout::MeshUvTransforms, diffuseTransmission));

static_assert(sizeof(glm::vec4) == sizeof(float[4]));
static_assert(sizeof(glm::vec3) == sizeof(float[3]));
static_assert(sizeof(glm::mat4) == sizeof(float[16]));
static_assert(layout::POINT_SPAWN == static_cast<uint32_t>(PointKind::Spawn));
static_assert(layout::POINT_TRIGGER ==
              static_cast<uint32_t>(PointKind::Trigger));
static_assert(layout::LIGHT_POINT == static_cast<uint32_t>(LightKind::Point));
static_assert(layout::LIGHT_SPOT == static_cast<uint32_t>(LightKind::Spot));
static_assert(layout::CHANNEL_TRANSLATION ==
              static_cast<uint32_t>(ChannelPath::Translation));
static_assert(layout::CHANNEL_ROTATION ==
              static_cast<uint32_t>(ChannelPath::Rotation));
static_assert(layout::CHANNEL_SCALE ==
              static_cast<uint32_t>(ChannelPath::Scale));
static_assert(layout::CHANNEL_WEIGHTS ==
              static_cast<uint32_t>(ChannelPath::Weights));
static_assert(layout::INTERPOLATION_STEP ==
              static_cast<uint32_t>(Interpolation::Step));
static_assert(layout::INTERPOLATION_LINEAR ==
              static_cast<uint32_t>(Interpolation::Linear));
static_assert(layout::INTERPOLATION_CUBIC_SPLINE ==
              static_cast<uint32_t>(Interpolation::CubicSpline));

// Reads the bytes of a .spnga file into the same ModelData form the importers
// produce, so buildMesh() does not care which path a model came from. `name` is
// for messages and image names. On failure, returns an empty ModelData and sets
// error. error is left alone on success, so pass an empty string.
ModelData read(std::span<const uint8_t> bytes, const std::string& name,
               std::string& error);

// Mesh count from the header alone, for progress-bar sizing, so `bytes` can
// hold only the header. On failure, returns 0 and sets error.
std::size_t readMeshCount(std::span<const uint8_t> bytes,
                          const std::string& name, std::string& error);

}  // namespace sponge::asset::model
