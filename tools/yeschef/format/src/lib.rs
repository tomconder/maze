//! On-disk layout of the baked asset files: the model container (`.spnga`),
//! the shader pack (`shaders.spnga`), the font file (see [`font`]) and the
//! asset pack (see [`archive`]).
//!
//! This crate owns the layout. `cbindgen` turns it into
//! `sponge/src/asset/format/assetlayout.generated.hpp`, which the C++ readers
//! include, so the converter and the engine cannot disagree.
//! Every struct is `repr(C)` and little endian. All offsets are absolute from
//! the start of the file.
//!
//! `magic` sits at offset 0 and `version` at offset 8 in each file header, and
//! they stay there. Bump the version for any change to a layout, a field order, the
//! meaning of a field or the texture reference convention. The engine rejects
//! a version it does not know.

pub mod archive;
pub mod font;
pub mod ktx2;
pub mod model;
pub mod shaderpack;

use std::mem::{offset_of, size_of};

/// Number of texture slots in a mesh entry. The order is albedo, normal,
/// occlusion, emissive, metallic-roughness, diffuse transmission.
pub const TEXTURE_SLOTS: usize = 6;

/// Bytes of a point name. A shorter name is padded with zeros.
pub const POINT_NAME_BYTES: usize = 32;

/// `PointEntry::kind` values.
pub const POINT_SPAWN: u32 = 0;
pub const POINT_TRIGGER: u32 = 1;

/// `LightEntry::kind` values.
pub const LIGHT_POINT: u32 = 0;
pub const LIGHT_SPOT: u32 = 1;

/// Bytes of an animation name. A shorter name is padded with zeros.
pub const ANIMATION_NAME_BYTES: usize = 32;

/// `ChannelEntry::path` values: the node property a channel drives.
pub const CHANNEL_TRANSLATION: u32 = 0;
pub const CHANNEL_ROTATION: u32 = 1;
pub const CHANNEL_SCALE: u32 = 2;
pub const CHANNEL_WEIGHTS: u32 = 3;

/// `ChannelEntry::interpolation` values.
pub const INTERPOLATION_STEP: u32 = 0;
pub const INTERPOLATION_LINEAR: u32 = 1;
pub const INTERPOLATION_CUBIC_SPLINE: u32 = 2;

/// `MeshEntry::driver_node` of a mesh that no animated node moves, and
/// `MeshEntry::morph_node` of a mesh that no channel gives weights.
pub const NO_DRIVER: i32 = -1;

/// The most morph targets a mesh has. The baker keeps the offsets in its
/// vertex, and the mesh optimizer takes vertices of 256 bytes at most.
pub const MAX_MORPH_TARGETS: usize = 4;

/// Model container version.
/// A vertex color that leaves the albedo as it is.
pub const COLOR_WHITE: u32 = 0xFFFF_FFFF;

/// Sampler wrap modes. 0 is the default, so a zeroed transform repeats.
pub const WRAP_REPEAT: u8 = 0;
pub const WRAP_MIRRORED_REPEAT: u8 = 1;
pub const WRAP_CLAMP_TO_EDGE: u8 = 2;

pub const ASSET_VERSION: u32 = 21;

/// Model container magic, the bytes `SPNGA\0\0\0` read as a little endian
/// integer.
pub const ASSET_MAGIC: u64 = 0x0000_0041_474E_5053;

/// A sphere and the simplification error inside it, in model units. The error
/// is how far the simplified surface can be from LOD0.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct ClusterBounds {
    pub center: [f32; 3],
    pub radius: f32,
    pub error: f32,
}

/// One cluster of a mesh's cluster LOD hierarchy: a range of the mesh indices.
/// A view draws a cluster when its error test passes for `bounds` and fails
/// for `parent`. `bounds.error` is 0 for a LOD0 cluster. `parent.error` is
/// `FLT_MAX` for a cluster with no coarser version.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct MeshCluster {
    pub first_index: u32,
    pub index_count: u32,
    /// 0 is LOD0.
    pub depth: u32,
    pub bounds: ClusterBounds,
    pub parent: ClusterBounds,
}

/// What a baked model stores and what the GPU reads. `normal` and `tangent`
/// are signed normalized 10:10:10:2 integers (packed 2_10_10_10).
/// Positions and UVs stay float.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct PackedVertex {
    pub position: [f32; 3],
    pub tex_coords: [f32; 2],
    /// xyz; w unused.
    pub normal: u32,
    /// xyz; w is the bitangent sign, -1 or 1.
    pub tangent: u32,
    /// glTF `COLOR_0`, linear RGBA as four unsigned normalized bytes, red in the
    /// lowest. `COLOR_WHITE` when the mesh has none.
    pub color: u32,
}

/// What a skinned mesh stores per vertex, in the order of its `PackedVertex`
/// array. The GPU reads it with the vertex index.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct SkinVertex {
    /// Indices into the model's `JointEntry` table, not into one skin: a
    /// model with several skins has one table. A joint with no weight is 0.
    pub joints: [u16; 4],
    /// The four weights as unsigned normalized bytes, the first joint in the
    /// lowest. They add up to 255, or all are 0 for a vertex no joint moves.
    pub weights: u32,
}

/// How one morph target moves one vertex. The vertex is `weight` times this
/// further along, where the weight is that of the target.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct MorphDelta {
    pub position: [f32; 3],
    /// Added to the normal, which is then normalized.
    pub normal: [f32; 3],
}

/// How a mesh samples one of its textures. KHR_texture_transform: the matrix is
/// `translate(offset) * rotate(rotation) * scale(scale)`; `rotation` is in
/// radians. `wrap_s` and `wrap_t` are the sampler's `WRAP_*` modes.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct UvTransform {
    pub offset: [f32; 2],
    pub scale: [f32; 2],
    pub rotation: f32,
    pub wrap_s: u8,
    pub wrap_t: u8,
    pub padding: [u8; 2],
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct MeshUvTransforms {
    pub albedo: UvTransform,
    pub normal: UvTransform,
    pub occlusion: UvTransform,
    pub emissive: UvTransform,
    pub metallic_roughness: UvTransform,
    pub diffuse_transmission: UvTransform,
}

/// Start of a model container.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct AssetHeader {
    /// The bytes of `ASSET_MAGIC`.
    pub magic: [u8; 8],
    pub version: u32,
    /// `size_of::<PackedVertex>()` at bake time.
    pub vertex_size: u32,
    pub mesh_count: u32,
    pub texture_count: u32,
    /// `PointEntry[point_count]` follow the texture entries.
    pub point_count: u32,
    /// `LightEntry[light_count]` follow the point entries.
    pub light_count: u32,
    /// `[f32; 3][collision_vertex_count]`, in world space. Empty when the
    /// model has no collision.
    pub collision_vertex_offset: u32,
    pub collision_vertex_count: u32,
    /// `u32[collision_index_count]`, three per triangle.
    pub collision_index_offset: u32,
    pub collision_index_count: u32,
    /// `NodeEntry[node_count]` follow the light entries. 0 when the model has
    /// no animation.
    pub node_count: u32,
    /// `AnimationEntry[animation_count]` follow the node entries.
    pub animation_count: u32,
    /// `ChannelEntry[channel_count]` follow the animation entries. Each
    /// animation owns a run of them.
    pub channel_count: u32,
    /// `JointEntry[joint_count]` follow the channel entries. The skins of the
    /// file, one after the other. A model with joints has its node entries.
    pub joint_count: u32,
}

/// A named point of the model: a spawn point or a trigger.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct PointEntry {
    /// `POINT_SPAWN` or `POINT_TRIGGER`.
    pub kind: u32,
    pub name: [u8; POINT_NAME_BYTES],
    /// World transform, column major.
    pub world: [f32; 16],
}

/// A `KHR_lights_punctual` point or spot light, in world space.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct LightEntry {
    /// `LIGHT_POINT` or `LIGHT_SPOT`.
    pub kind: u32,
    pub color: [f32; 3],
    /// Candela, as the file gives it.
    pub intensity: f32,
    /// World units. 0 means the file gives no range.
    pub range: f32,
    /// Radians. Both are 0 for a point light.
    pub inner_cone_angle: f32,
    pub outer_cone_angle: f32,
    /// World transform, column major. A spot light shines along -Z.
    pub world: [f32; 16],
}

/// A glTF node of an animated model, with the transform it has at rest.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct NodeEntry {
    /// Index into the node entries, or -1 for a root.
    pub parent: i32,
    pub translation: [f32; 3],
    /// Unit quaternion, x y z w.
    pub rotation: [f32; 4],
    pub scale: [f32; 3],
}

/// One animation clip: a run of `ChannelEntry` that play together.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct AnimationEntry {
    pub name: [u8; ANIMATION_NAME_BYTES],
    /// Seconds: the last key time of any channel.
    pub duration: f32,
    /// Index into the channel entries.
    pub first_channel: u32,
    pub channel_count: u32,
}

/// One property of one node over time.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct ChannelEntry {
    /// Index into the node entries.
    pub node: u32,
    /// `CHANNEL_*`.
    pub path: u32,
    /// `INTERPOLATION_*`.
    pub interpolation: u32,
    /// At least 1.
    pub key_count: u32,
    /// `f32[key_count]`, seconds, rising.
    pub times_offset: u32,
    /// `f32[key_count * N]`, with N the `width`. A cubic spline has three
    /// values per key: the in tangent, the value and the out tangent, so
    /// `key_count * 3 * N`.
    pub values_offset: u32,
    /// Floats of one value: 3 for a translation or a scale, 4 for a rotation,
    /// and for weights the number of morph targets of the node.
    pub width: u32,
}

/// A joint of a skin: the node that moves it, and the matrix that carries a
/// point from the space of the mesh to the space of the joint at rest.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct JointEntry {
    /// Index into the node entries.
    pub node: u32,
    /// Column major.
    pub inverse_bind: [f32; 16],
}

/// One mesh. The `mesh_count` entries follow the header. Vertex, index and
/// cluster blobs start on a 16-byte boundary.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct MeshEntry {
    pub vertex_offset: u32,
    pub vertex_count: u32,
    pub index_offset: u32,
    pub index_count: u32,
    /// `MeshCluster[cluster_count]`.
    pub cluster_offset: u32,
    /// At least 1.
    pub cluster_count: u32,
    /// `[f32; 16][instance_count]`, column major model matrices. With
    /// none, the vertices are in world space and the mesh is drawn once.
    pub instance_offset: u32,
    /// 0 when the vertices are in world space, else the number of draws.
    pub instance_count: u32,
    /// The node that moves this mesh, or `NO_DRIVER`. The mesh has one
    /// instance, its matrix at rest, and the vertices are in node space.
    pub driver_node: i32,
    /// `SkinVertex[vertex_count]`, or 0 when no joint moves the mesh. The
    /// vertices are in the space the joints work in, there is one instance, the
    /// identity, and the node of the mesh does not place it.
    pub skin_offset: u32,
    /// `MorphDelta[vertex_count * morph_target_count]`, the targets of one
    /// vertex together, or 0 when a channel gives the mesh no weights. The
    /// vertices are in node space.
    pub morph_offset: u32,
    pub morph_target_count: u32,
    /// The node whose weights the channels animate, or `NO_DRIVER`.
    pub morph_node: i32,
    /// The weights at rest. The first `morph_target_count` count.
    pub morph_weights: [f32; MAX_MORPH_TARGETS],
    /// Index into the texture table, or -1 when the slot is empty.
    pub texture_index: [i32; TEXTURE_SLOTS],
    pub metallic_factor: f32,
    pub roughness_factor: f32,
    pub clearcoat_factor: f32,
    pub clearcoat_roughness_factor: f32,
    /// 0 opaque, 1 mask, 2 blend.
    pub alpha_mode: u32,
    /// glTF MASK cutoff, else 0.
    pub alpha_cutoff: f32,
    /// 0 or 1.
    pub double_sided: u32,
    /// 0 lit, 1 unlit (`KHR_materials_unlit`).
    pub shading: u32,
    /// Linear RGBA.
    pub base_color_factor: [f32; 4],
    /// rgb is the color, w the factor.
    pub diffuse_transmission: [f32; 4],
    /// Linear. Scales the emissive texture, or is the emission with none.
    pub emissive_factor: [f32; 3],
    /// Scales the xy of a tangent space normal.
    pub normal_scale: f32,
    /// How far the occlusion texture darkens, 0 to 1.
    pub occlusion_strength: f32,
    pub uv_transforms: MeshUvTransforms,
}

/// One KTX2 file stored whole. The `texture_count` entries follow the mesh
/// entries.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct TextureEntry {
    pub offset: u32,
    pub size: u32,
}

// A size or offset change shows up here first. Change the version in the same
// edit.
const _: () = {
    assert!(ASSET_MAGIC == u64::from_le_bytes(*b"SPNGA\0\0\0"));
    assert!(size_of::<PackedVertex>() == 32);
    assert!(offset_of!(PackedVertex, tangent) == 24);
    assert!(offset_of!(PackedVertex, color) == 28);
    assert!(size_of::<ClusterBounds>() == 20);
    assert!(size_of::<MeshCluster>() == 52);
    assert!(size_of::<UvTransform>() == 24);
    assert!(size_of::<MeshUvTransforms>() == 144);
    assert!(size_of::<AssetHeader>() == 64);
    assert!(size_of::<PointEntry>() == 100);
    assert!(size_of::<LightEntry>() == 96);
    assert!(size_of::<MeshEntry>() == 320);
    assert!(size_of::<NodeEntry>() == 44);
    assert!(size_of::<AnimationEntry>() == 44);
    assert!(size_of::<ChannelEntry>() == 28);
    assert!(size_of::<MorphDelta>() == 24);
    assert!(size_of::<SkinVertex>() == 12);
    assert!(size_of::<JointEntry>() == 68);
    assert!(size_of::<TextureEntry>() == 8);
};
