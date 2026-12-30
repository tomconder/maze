// Generated from tools/yeschef/format by cbindgen. Do not edit.
// To change the layout, edit the Rust source and run
//   UPDATE_LAYOUT_HEADER=1 cargo test
// in tools/yeschef.

#pragma once

#include <cstdint>
#include <cstddef>

namespace sponge::asset::layout {

/// Number of texture slots in a mesh entry. The order is albedo, normal,
/// occlusion, emissive, metallic-roughness, diffuse transmission.
constexpr static const size_t TEXTURE_SLOTS = 6;

/// Bytes of a point name. A shorter name is padded with zeros.
constexpr static const size_t POINT_NAME_BYTES = 32;

/// `PointEntry::kind` values.
constexpr static const uint32_t POINT_SPAWN = 0;

constexpr static const uint32_t POINT_TRIGGER = 1;

/// `LightEntry::kind` values.
constexpr static const uint32_t LIGHT_POINT = 0;

constexpr static const uint32_t LIGHT_SPOT = 1;

/// Bytes of an animation name. A shorter name is padded with zeros.
constexpr static const size_t ANIMATION_NAME_BYTES = 32;

/// `ChannelEntry::path` values: the node property a channel drives.
constexpr static const uint32_t CHANNEL_TRANSLATION = 0;

constexpr static const uint32_t CHANNEL_ROTATION = 1;

constexpr static const uint32_t CHANNEL_SCALE = 2;

constexpr static const uint32_t CHANNEL_WEIGHTS = 3;

/// `ChannelEntry::interpolation` values.
constexpr static const uint32_t INTERPOLATION_STEP = 0;

constexpr static const uint32_t INTERPOLATION_LINEAR = 1;

constexpr static const uint32_t INTERPOLATION_CUBIC_SPLINE = 2;

/// `MeshEntry::driver_node` of a mesh that no animated node moves, and
/// `MeshEntry::morph_node` of a mesh that no channel gives weights.
constexpr static const int32_t NO_DRIVER = -1;

/// The most morph targets a mesh has. The baker keeps the offsets in its
/// vertex, and the mesh optimizer takes vertices of 256 bytes at most.
constexpr static const size_t MAX_MORPH_TARGETS = 4;

/// Model container version.
/// A vertex color that leaves the albedo as it is.
constexpr static const uint32_t COLOR_WHITE = 4294967295;

/// Sampler wrap modes. 0 is the default, so a zeroed transform repeats.
constexpr static const uint8_t WRAP_REPEAT = 0;

constexpr static const uint8_t WRAP_MIRRORED_REPEAT = 1;

constexpr static const uint8_t WRAP_CLAMP_TO_EDGE = 2;

constexpr static const uint32_t ASSET_VERSION = 21;

/// Model container magic, the bytes `SPNGA\0\0\0` read as a little endian
/// integer.
constexpr static const uint64_t ASSET_MAGIC = 280369188947;

/// Asset pack version.
constexpr static const uint32_t ARCHIVE_VERSION = 1;

/// Index magic, the bytes `SPNGPK\0\0` read as a little endian integer.
constexpr static const uint64_t ARCHIVE_MAGIC = 82808165781587;

/// Data file magic, the bytes `SPNGPD\0\0` read as a little endian integer.
constexpr static const uint64_t ARCHIVE_DATA_MAGIC = 75111584387155;

/// Each entry starts on a multiple of this many bytes in its data file.
constexpr static const uint64_t ARCHIVE_ALIGNMENT = 4096;

/// The only compression value that the readers accept.
constexpr static const uint32_t ARCHIVE_COMPRESSION_NONE = 0;

/// Font file magic, the bytes `SPNGF\0\0\0` read as a little endian integer.
constexpr static const uint64_t FONT_MAGIC = 301844025427;

/// Font file version. Increase when the layout or [`SUBPIXEL_PHASES`]
/// changes.
constexpr static const uint32_t FONT_VERSION = 3;

/// Horizontal subpixel positions baked per glyph, in 1/4 pixel steps.
constexpr static const uint32_t SUBPIXEL_PHASES = 4;

/// Bump when the layout changes. 1 was a NUL-separated text pack, which had
/// no header. 2 held text shaders as well as SPIR-V.
constexpr static const uint32_t SHADERPACK_VERSION = 3;

/// A sphere and the simplification error inside it, in model units. The error
/// is how far the simplified surface can be from LOD0.
struct ClusterBounds {
  float center[3];
  float radius;
  float error;
};

/// One cluster of a mesh's cluster LOD hierarchy: a range of the mesh indices.
/// A view draws a cluster when its error test passes for `bounds` and fails
/// for `parent`. `bounds.error` is 0 for a LOD0 cluster. `parent.error` is
/// `FLT_MAX` for a cluster with no coarser version.
struct MeshCluster {
  uint32_t firstIndex;
  uint32_t indexCount;
  /// 0 is LOD0.
  uint32_t depth;
  ClusterBounds bounds;
  ClusterBounds parent;
};

/// What a baked model stores and what the GPU reads. `normal` and `tangent`
/// are signed normalized 10:10:10:2 integers (packed 2_10_10_10).
/// Positions and UVs stay float.
struct PackedVertex {
  float position[3];
  float texCoords[2];
  /// xyz; w unused.
  uint32_t normal;
  /// xyz; w is the bitangent sign, -1 or 1.
  uint32_t tangent;
  /// glTF `COLOR_0`, linear RGBA as four unsigned normalized bytes, red in the
  /// lowest. `COLOR_WHITE` when the mesh has none.
  uint32_t color;
};

/// How a mesh samples one of its textures. KHR_texture_transform: the matrix is
/// `translate(offset) * rotate(rotation) * scale(scale)`; `rotation` is in
/// radians. `wrap_s` and `wrap_t` are the sampler's `WRAP_*` modes.
struct UvTransform {
  float offset[2];
  float scale[2];
  float rotation;
  uint8_t wrapS;
  uint8_t wrapT;
  uint8_t padding[2];
};

struct MeshUvTransforms {
  UvTransform albedo;
  UvTransform normal;
  UvTransform occlusion;
  UvTransform emissive;
  UvTransform metallicRoughness;
  UvTransform diffuseTransmission;
};

/// Start of a model container.
struct AssetHeader {
  /// The bytes of `ASSET_MAGIC`.
  uint8_t magic[8];
  uint32_t version;
  /// `size_of::<PackedVertex>()` at bake time.
  uint32_t vertexSize;
  uint32_t meshCount;
  uint32_t textureCount;
  /// `PointEntry[point_count]` follow the texture entries.
  uint32_t pointCount;
  /// `LightEntry[light_count]` follow the point entries.
  uint32_t lightCount;
  /// `[f32; 3][collision_vertex_count]`, in world space. Empty when the
  /// model has no collision.
  uint32_t collisionVertexOffset;
  uint32_t collisionVertexCount;
  /// `u32[collision_index_count]`, three per triangle.
  uint32_t collisionIndexOffset;
  uint32_t collisionIndexCount;
  /// `NodeEntry[node_count]` follow the light entries. 0 when the model has
  /// no animation.
  uint32_t nodeCount;
  /// `AnimationEntry[animation_count]` follow the node entries.
  uint32_t animationCount;
  /// `ChannelEntry[channel_count]` follow the animation entries. Each
  /// animation owns a run of them.
  uint32_t channelCount;
  /// `JointEntry[joint_count]` follow the channel entries. The skins of the
  /// file, one after the other. A model with joints has its node entries.
  uint32_t jointCount;
};

/// One mesh. The `mesh_count` entries follow the header. Vertex, index and
/// cluster blobs start on a 16-byte boundary.
struct MeshEntry {
  uint32_t vertexOffset;
  uint32_t vertexCount;
  uint32_t indexOffset;
  uint32_t indexCount;
  /// `MeshCluster[cluster_count]`.
  uint32_t clusterOffset;
  /// At least 1.
  uint32_t clusterCount;
  /// `[f32; 16][instance_count]`, column major model matrices. With
  /// none, the vertices are in world space and the mesh is drawn once.
  uint32_t instanceOffset;
  /// 0 when the vertices are in world space, else the number of draws.
  uint32_t instanceCount;
  /// The node that moves this mesh, or `NO_DRIVER`. The mesh has one
  /// instance, its matrix at rest, and the vertices are in node space.
  int32_t driverNode;
  /// `SkinVertex[vertex_count]`, or 0 when no joint moves the mesh. The
  /// vertices are in the space the joints work in, there is one instance, the
  /// identity, and the node of the mesh does not place it.
  uint32_t skinOffset;
  /// `MorphDelta[vertex_count * morph_target_count]`, the targets of one
  /// vertex together, or 0 when a channel gives the mesh no weights. The
  /// vertices are in node space.
  uint32_t morphOffset;
  uint32_t morphTargetCount;
  /// The node whose weights the channels animate, or `NO_DRIVER`.
  int32_t morphNode;
  /// The weights at rest. The first `morph_target_count` count.
  float morphWeights[MAX_MORPH_TARGETS];
  /// Index into the texture table, or -1 when the slot is empty.
  int32_t textureIndex[TEXTURE_SLOTS];
  float metallicFactor;
  float roughnessFactor;
  float clearcoatFactor;
  float clearcoatRoughnessFactor;
  /// 0 opaque, 1 mask, 2 blend.
  uint32_t alphaMode;
  /// glTF MASK cutoff, else 0.
  float alphaCutoff;
  /// 0 or 1.
  uint32_t doubleSided;
  /// 0 lit, 1 unlit (`KHR_materials_unlit`).
  uint32_t shading;
  /// Linear RGBA.
  float baseColorFactor[4];
  /// rgb is the color, w the factor.
  float diffuseTransmission[4];
  /// Linear. Scales the emissive texture, or is the emission with none.
  float emissiveFactor[3];
  /// Scales the xy of a tangent space normal.
  float normalScale;
  /// How far the occlusion texture darkens, 0 to 1.
  float occlusionStrength;
  MeshUvTransforms uvTransforms;
};

/// One KTX2 file stored whole. The `texture_count` entries follow the mesh
/// entries.
struct TextureEntry {
  uint32_t offset;
  uint32_t size;
};

/// A named point of the model: a spawn point or a trigger.
struct PointEntry {
  /// `POINT_SPAWN` or `POINT_TRIGGER`.
  uint32_t kind;
  uint8_t name[POINT_NAME_BYTES];
  /// World transform, column major.
  float world[16];
};

/// A `KHR_lights_punctual` point or spot light, in world space.
struct LightEntry {
  /// `LIGHT_POINT` or `LIGHT_SPOT`.
  uint32_t kind;
  float color[3];
  /// Candela, as the file gives it.
  float intensity;
  /// World units. 0 means the file gives no range.
  float range;
  /// Radians. Both are 0 for a point light.
  float innerConeAngle;
  float outerConeAngle;
  /// World transform, column major. A spot light shines along -Z.
  float world[16];
};

/// A glTF node of an animated model, with the transform it has at rest.
struct NodeEntry {
  /// Index into the node entries, or -1 for a root.
  int32_t parent;
  float translation[3];
  /// Unit quaternion, x y z w.
  float rotation[4];
  float scale[3];
};

/// One animation clip: a run of `ChannelEntry` that play together.
struct AnimationEntry {
  uint8_t name[ANIMATION_NAME_BYTES];
  /// Seconds: the last key time of any channel.
  float duration;
  /// Index into the channel entries.
  uint32_t firstChannel;
  uint32_t channelCount;
};

/// One property of one node over time.
struct ChannelEntry {
  /// Index into the node entries.
  uint32_t node;
  /// `CHANNEL_*`.
  uint32_t path;
  /// `INTERPOLATION_*`.
  uint32_t interpolation;
  /// At least 1.
  uint32_t keyCount;
  /// `f32[key_count]`, seconds, rising.
  uint32_t timesOffset;
  /// `f32[key_count * N]`, with N the `width`. A cubic spline has three
  /// values per key: the in tangent, the value and the out tangent, so
  /// `key_count * 3 * N`.
  uint32_t valuesOffset;
  /// Floats of one value: 3 for a translation or a scale, 4 for a rotation,
  /// and for weights the number of morph targets of the node.
  uint32_t width;
};

/// What a skinned mesh stores per vertex, in the order of its `PackedVertex`
/// array. The GPU reads it with the vertex index.
struct SkinVertex {
  /// Indices into the model's `JointEntry` table, not into one skin: a
  /// model with several skins has one table. A joint with no weight is 0.
  uint16_t joints[4];
  /// The four weights as unsigned normalized bytes, the first joint in the
  /// lowest. They add up to 255, or all are 0 for a vertex no joint moves.
  uint32_t weights;
};

/// How one morph target moves one vertex. The vertex is `weight` times this
/// further along, where the weight is that of the target.
struct MorphDelta {
  float position[3];
  /// Added to the normal, which is then normalized.
  float normal[3];
};

/// A joint of a skin: the node that moves it, and the matrix that carries a
/// point from the space of the mesh to the space of the joint at rest.
struct JointEntry {
  /// Index into the node entries.
  uint32_t node;
  /// Column major.
  float inverseBind[16];
};

/// Start of a font file.
struct FontHeader {
  /// The bytes of `FONT_MAGIC`.
  uint8_t magic[8];
  uint32_t version;
  uint32_t slotCount;
  uint32_t slotMapCount;
  uint32_t tabularMapCount;
  uint32_t sizeCount;
  /// The KTX2 atlas, from the start of the file.
  uint32_t ktx2Offset;
  uint32_t ktx2Size;
  /// [`hash`] of the source font file, little endian.
  uint8_t sourceHash[8];
};

/// A codepoint and its glyph slot.
struct FontSlotEntry {
  uint32_t codepoint;
  uint32_t slot;
};

/// Start of one size.
struct FontSizeHeader {
  uint32_t pixels;
  float lineHeight;
  float ascender;
  uint32_t kerningCount;
};

/// The change in the first advance of a glyph pair.
struct FontKerningEntry {
  /// `first slot << 16 | second slot`.
  uint32_t pair;
  int32_t adjustment;
};

/// Atlas placement of one glyph at one size and phase. A width or height of 0
/// means nothing to draw.
struct FontGlyph {
  float uvLeft;
  float uvTop;
  float uvWidth;
  float uvHeight;
  int32_t bearingX;
  int32_t bearingY;
  int32_t width;
  int32_t height;
};

/// Start of the index.
struct ArchiveHeader {
  /// The bytes of `ARCHIVE_MAGIC`.
  uint8_t magic[8];
  uint32_t version;
  uint32_t entryCount;
  uint32_t dataFileCount;
  uint32_t namesSize;
  /// The same value in the index and in each data file of one build.
  uint64_t buildId;
};

/// One asset in the index.
struct ArchiveEntry {
  /// From the start of the names block.
  uint32_t nameOffset;
  uint32_t nameSize;
  uint32_t dataFile;
  uint32_t compression;
  /// From the start of the data file.
  uint64_t offset;
  /// Stored bytes.
  uint64_t size;
  /// Equals `size` when `compression` is 0.
  uint64_t rawSize;
};

/// Start of a data file.
struct ArchiveDataHeader {
  /// The bytes of `ARCHIVE_DATA_MAGIC`.
  uint8_t magic[8];
  uint32_t version;
  uint32_t dataFile;
  uint64_t buildId;
};

}  // namespace sponge::asset::layout
