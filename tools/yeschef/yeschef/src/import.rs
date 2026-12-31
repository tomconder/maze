//! glTF and GLB import. It reads a model into float vertices, materials and
//! decoded images. Tangents, packing and the cluster LOD are in `model.rs`.
//!
//! The rules:
//! - A node that has a mesh bakes its world transform into the vertices.
//!   Nodes are visited in index order, whether or not a scene lists them.
//!   A mesh that several nodes use, or that `EXT_mesh_gpu_instancing` repeats,
//!   stays in model space with a matrix per placement.
//! - A node that an animation moves, or that has such a node above it, keeps
//!   its mesh in node space. Each placement is its own mesh with one matrix and
//!   the index of the node that drives it.
//! - A mesh node with a skin keeps its vertices as the file has them: the
//!   joints place the mesh, and the transform of the node does not. It has one
//!   instance, the identity. The joints of every skin go in one table, and the
//!   joint indices of a vertex point into it.
//! - Only triangle lists are read, and only `TEXCOORD_0`.
//! - Authored tangents are kept when the primitive has normals. Otherwise
//!   `needs_tangents` is set and the tangent stage makes them.
//! - An image that cannot be read or decoded is dropped with a message, and
//!   the meshes that used it lose that texture.
//!
//! Two cases need a choice. A primitive with no normals gets flat
//! normals on unwelded vertices, so shared vertices shade correctly. A material
//! with no `pbrMetallicRoughness` object takes the glTF defaults (metallic 1,
//! roughness 1) because the `gltf` crate does not say whether the object was
//! there. A primitive with no material keeps the `Mesh` defaults.

use crate::bake::read_file;
use crate::image::{self, Rgba};
use anyhow::{Context, Result, bail};
use base64::Engine as _;
use glam::{Mat3, Mat4, Quat, Vec3};
use gltf::animation::util::ReadOutputs;
use gltf::json::Value;
use indexmap::IndexMap;
use rayon::prelude::*;
use std::collections::HashMap;
use std::path::{Path, PathBuf};
use yeschef_format::{
    MAX_MORPH_TARGETS, MeshUvTransforms, MorphDelta, UvTransform, WRAP_CLAMP_TO_EDGE,
    WRAP_MIRRORED_REPEAT, WRAP_REPEAT,
};

const TEXTURE_TRANSFORM: &str = "KHR_texture_transform";
const CLEARCOAT: &str = "KHR_materials_clearcoat";
const DIFFUSE_TRANSMISSION: &str = "KHR_materials_diffuse_transmission";
const EMISSIVE_STRENGTH: &str = "KHR_materials_emissive_strength";
const UNLIT: &str = "KHR_materials_unlit";
const LIGHTS_PUNCTUAL: &str = "KHR_lights_punctual";
const MESH_GPU_INSTANCING: &str = "EXT_mesh_gpu_instancing";

/// A mesh node whose name ends in this is collision, not scenery.
const COLLISION_SUFFIX: &str = "_col";
/// The `extras` key of a node that marks a point, and its values.
const POINT_TYPE_KEY: &str = "type";
const SPAWN_TYPE: &str = "spawn";
const TRIGGER_TYPE: &str = "trigger";

/// Plain floats with no padding, so the mesh optimizer can compare vertices
/// byte by byte.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Vertex {
    pub position: [f32; 3],
    pub normal: [f32; 3],
    /// xyz; w is the bitangent sign. Zero until the tangent stage runs, when
    /// the mesh has `needs_tangents`.
    pub tangent: [f32; 4],
    pub tex_coords: [f32; 2],
    /// Linear RGBA, `COLOR_0`. White when the primitive has none.
    pub color: [f32; 4],
    /// Indices into `Model::joints`. Zero for a mesh that no skin moves.
    pub joints: [u16; 4],
    /// Add up to 1, or all 0 for a vertex no joint moves.
    pub weights: [f32; 4],
    /// What each morph target of the mesh adds, in the space of the vertex. All
    /// 0 for a mesh whose weights no channel animates.
    pub morph: [MorphDelta; MAX_MORPH_TARGETS],
}

impl Default for Vertex {
    fn default() -> Self {
        Self {
            position: [0.0; 3],
            normal: [0.0; 3],
            tangent: [0.0; 4],
            tex_coords: [0.0; 2],
            color: [1.0; 4],
            joints: [0; 4],
            weights: [0.0; 4],
            morph: [MorphDelta::default(); MAX_MORPH_TARGETS],
        }
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum AlphaMode {
    #[default]
    Opaque = 0,
    Mask = 1,
    Blend = 2,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Shading {
    #[default]
    Lit = 0,
    Unlit = 1,
}

/// Places in `Model::images`. A slot is `None` when the material has no such
/// texture or its image was dropped.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Textures {
    pub albedo: Option<u32>,
    pub normal: Option<u32>,
    pub occlusion: Option<u32>,
    pub emissive: Option<u32>,
    pub metallic_roughness: Option<u32>,
    pub diffuse_transmission: Option<u32>,
}

impl Textures {
    /// The slots in the order of the baked file: albedo, normal, occlusion,
    /// emissive, metallic-roughness, diffuse transmission.
    pub fn slots(&self) -> [Option<u32>; 6] {
        [
            self.albedo,
            self.normal,
            self.occlusion,
            self.emissive,
            self.metallic_roughness,
            self.diffuse_transmission,
        ]
    }

    fn slots_mut(&mut self) -> [&mut Option<u32>; 6] {
        [
            &mut self.albedo,
            &mut self.normal,
            &mut self.occlusion,
            &mut self.emissive,
            &mut self.metallic_roughness,
            &mut self.diffuse_transmission,
        ]
    }
}

/// One triangle list with its material.
#[derive(Clone, Debug)]
pub struct Mesh {
    pub vertices: Vec<Vertex>,
    pub indices: Vec<u32>,
    /// The tangents are not authored and still have to be generated.
    pub needs_tangents: bool,
    pub textures: Textures,
    /// Linear RGBA.
    pub base_color_factor: [f32; 4],
    pub metallic_factor: f32,
    pub roughness_factor: f32,
    pub alpha_mode: AlphaMode,
    /// For `Mask` only, else 0.
    pub alpha_cutoff: f32,
    pub double_sided: bool,
    pub shading: Shading,
    pub clearcoat_factor: f32,
    pub clearcoat_roughness_factor: f32,
    /// rgb is the color, w the factor.
    pub diffuse_transmission: [f32; 4],
    /// Linear. `emissiveFactor` times `KHR_materials_emissive_strength`. It
    /// scales the emissive texture, or is the emission with none.
    pub emissive_factor: [f32; 3],
    /// Scales the xy of a tangent space normal.
    pub normal_scale: f32,
    /// How far the occlusion texture darkens, 0 to 1.
    pub occlusion_strength: f32,
    pub uv_transforms: MeshUvTransforms,
    /// Empty: the vertices are in world space, and the mesh is drawn once.
    /// Otherwise they are in model space, and the mesh is drawn once per
    /// matrix. Every matrix keeps the winding of the vertices.
    pub instances: Vec<Mat4>,
    /// The node an animation moves this mesh with. It has one instance, its
    /// matrix at rest.
    pub driver: Option<u32>,
    /// The vertices carry joints and weights. They are in the space the joints
    /// work in, with one instance, the identity.
    pub skinned: bool,
    /// The node whose weights the animations drive. The vertices carry one
    /// offset per weight. Unlike `driver` it is set for a skinned mesh too.
    pub morph_node: Option<u32>,
    /// The weights at rest, one per morph target.
    pub morph_weights: Vec<f32>,
}

impl Default for Mesh {
    fn default() -> Self {
        Self {
            vertices: Vec::new(),
            indices: Vec::new(),
            needs_tangents: false,
            textures: Textures::default(),
            base_color_factor: [1.0; 4],
            metallic_factor: 0.0,
            roughness_factor: 0.5,
            alpha_mode: AlphaMode::Opaque,
            alpha_cutoff: 0.0,
            double_sided: false,
            shading: Shading::Lit,
            clearcoat_factor: 0.0,
            clearcoat_roughness_factor: 0.0,
            diffuse_transmission: [1.0, 1.0, 1.0, 0.0],
            emissive_factor: [0.0; 3],
            normal_scale: 1.0,
            occlusion_strength: 1.0,
            uv_transforms: MeshUvTransforms {
                albedo: IDENTITY,
                normal: IDENTITY,
                occlusion: IDENTITY,
                emissive: IDENTITY,
                metallic_roughness: IDENTITY,
                diffuse_transmission: IDENTITY,
            },
            instances: Vec::new(),
            driver: None,
            skinned: false,
            morph_node: None,
            morph_weights: Vec::new(),
        }
    }
}

pub struct Image {
    /// The file and the part of it, for messages. One image has one name.
    pub name: String,
    pub rgba: Rgba,
}

/// The collision meshes of a model in world space, as one triangle list.
#[derive(Debug, Default)]
pub struct CollisionMesh {
    pub positions: Vec<[f32; 3]>,
    pub indices: Vec<u32>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PointKind {
    Spawn,
    Trigger,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum LightKind {
    Point,
    Spot,
}

/// A `KHR_lights_punctual` point or spot light, with the world matrix of its
/// node. Intensity and range are as the file gives them.
#[derive(Debug)]
pub struct Light {
    pub kind: LightKind,
    pub color: [f32; 3],
    pub intensity: f32,
    pub range: Option<f32>,
    pub inner_cone_angle: f32,
    pub outer_cone_angle: f32,
    pub world: Mat4,
}

/// An empty node that the file marks with `extras: { "type": ... }`.
#[derive(Debug)]
pub struct NamedPoint {
    pub kind: PointKind,
    pub name: String,
    pub world: Mat4,
}

/// A node of an animated model, with the transform it has at rest.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Node {
    pub parent: Option<u32>,
    pub translation: [f32; 3],
    /// Unit quaternion, x y z w.
    pub rotation: [f32; 4],
    pub scale: [f32; 3],
}

/// The node property a channel drives. The values are the format's
/// `CHANNEL_*` constants.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ChannelPath {
    Translation = 0,
    Rotation = 1,
    Scale = 2,
    Weights = 3,
}

/// How a channel goes between keys. The values are the format's
/// `INTERPOLATION_*` constants.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Interpolation {
    Step = 0,
    Linear = 1,
    CubicSpline = 2,
}

/// One property of one node over time.
#[derive(Clone, Debug)]
pub struct Channel {
    pub node: u32,
    pub path: ChannelPath,
    pub interpolation: Interpolation,
    /// Seconds, rising.
    pub times: Vec<f32>,
    /// `width` floats a key. A cubic spline has three of those a key: in
    /// tangent, value, out tangent.
    pub values: Vec<f32>,
    /// 3 for a translation or a scale, 4 for a rotation, and for weights the
    /// number of morph targets of the node's mesh.
    pub width: u32,
}

/// A clip: channels that play together.
#[derive(Clone, Debug)]
pub struct Animation {
    pub name: String,
    /// Seconds: the last key time of any channel.
    pub duration: f32,
    pub channels: Vec<Channel>,
}

/// A joint of a skin.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Joint {
    /// The node that moves it.
    pub node: u32,
    /// Column major: mesh space to the space of the joint at rest.
    pub inverse_bind: [f32; 16],
}

/// Where the joints of the skin a mesh uses start in `Model::joints`, and how
/// many it has.
#[derive(Clone, Copy, Debug)]
struct SkinRange {
    first: u32,
    count: u32,
}

#[derive(Default)]
pub struct Model {
    pub images: Vec<Image>,
    pub meshes: Vec<Mesh>,
    pub collision: CollisionMesh,
    pub points: Vec<NamedPoint>,
    pub lights: Vec<Light>,
    /// Every node of the file, when it has animations or skins. Else empty.
    pub nodes: Vec<Node>,
    pub animations: Vec<Animation>,
    /// The joints of every skin, the skins one after the other.
    pub joints: Vec<Joint>,
}

const IDENTITY: UvTransform = UvTransform {
    offset: [0.0, 0.0],
    scale: [1.0, 1.0],
    rotation: 0.0,
    wrap_s: WRAP_REPEAT,
    wrap_t: WRAP_REPEAT,
    padding: [0; 2],
};

/// The files `path` reads besides itself: external buffers and images. Empty
/// for a GLB with no files, for data URIs, and when the file does not parse.
pub fn dependencies(path: &Path) -> Vec<PathBuf> {
    let Ok(bytes) = std::fs::read(path) else {
        return Vec::new();
    };
    let Ok(gltf) = gltf::Gltf::from_slice_without_validation(&bytes) else {
        return Vec::new();
    };
    let base = path.parent().unwrap_or(Path::new(""));
    let buffers = gltf.buffers().filter_map(|buffer| match buffer.source() {
        gltf::buffer::Source::Uri(uri) => Some(uri),
        gltf::buffer::Source::Bin => None,
    });
    let images = gltf.images().filter_map(|image| match image.source() {
        gltf::image::Source::Uri { uri, .. } => Some(uri),
        gltf::image::Source::View { .. } => None,
    });
    buffers
        .chain(images)
        .filter(|uri| !uri.starts_with("data:"))
        .map(|uri| base.join(percent_decode(uri)))
        .collect()
}

/// Required extensions that leave the data layout alone, or that the reader
/// below handles: quantized attributes, texture transforms and the material
/// extensions that `apply_material` reads. A file that requires another one
/// would load and look wrong.
fn supported(extension: &str) -> bool {
    matches!(
        extension,
        "KHR_mesh_quantization"
            | "KHR_texture_transform"
            | CLEARCOAT
            | DIFFUSE_TRANSMISSION
            | EMISSIVE_STRENGTH
            | UNLIT
            | LIGHTS_PUNCTUAL
            | MESH_GPU_INSTANCING
    )
}

/// Parses and validates. The `gltf` crate rejects every required extension it
/// has no type for, so this runs the validation, skips those errors, and
/// checks the required extensions against `supported()` itself.
fn parse(bytes: &[u8]) -> Result<gltf::Gltf> {
    use gltf::json::validation::{Error, Validate};
    let gltf = gltf::Gltf::from_slice_without_validation(bytes)?;
    let mut errors = Vec::new();
    gltf.as_json()
        .validate(gltf.as_json(), gltf::json::Path::new, &mut |path, error| {
            if error != Error::Unsupported {
                errors.push(format!("{}: {error}", path()));
            }
        });
    if !errors.is_empty() {
        bail!("invalid glTF: {}", errors.join("; "));
    }
    if let Some(extension) = gltf.extensions_required().find(|name| !supported(name)) {
        bail!("the file requires {extension}, which is not supported");
    }
    Ok(gltf)
}

pub fn load(path: &Path) -> Result<Model> {
    let bytes = read_file(path)?;
    let gltf = parse(&bytes).with_context(|| format!("unable to parse {}", path.display()))?;
    let base = path.parent().unwrap_or(Path::new(""));

    let mut blob = gltf.blob.clone();
    let buffers = gltf
        .buffers()
        .map(|buffer| {
            match buffer.source() {
                gltf::buffer::Source::Bin => blob
                    .take()
                    .context("the file refers to a binary chunk it does not have"),
                gltf::buffer::Source::Uri(uri) => read_uri(uri, base),
            }
            .and_then(|data| {
                if data.len() < buffer.length() {
                    bail!("buffer {} is shorter than it says", buffer.index());
                }
                Ok(data)
            })
        })
        .collect::<Result<Vec<_>>>()
        .with_context(|| format!("unable to load buffers of {}", path.display()))?;

    // Bake each node's world transform into its mesh's vertices so files
    // authored Z-up (or otherwise offset) render as their node hierarchy
    // intends.
    let parent = parents(&gltf);
    let world = world_matrices(&gltf, &parent)?;
    let animations = read_animations(&gltf, &buffers, path)?;
    let driven = driven_nodes(&animations, &parent);
    let (joints, skins) = read_skins(&gltf, &buffers)?;
    let weighted = weighted_nodes(&animations, parent.len());
    let read_collision = || -> Result<Vec<Mesh>> {
        let fixed = MorphWeights::Fixed(Vec::new());
        let primitives: Vec<_> = gltf
            .nodes()
            .filter(is_collision)
            .filter_map(|node| node.mesh().map(|mesh| (world[node.index()], mesh)))
            .flat_map(|(world, mesh)| mesh.primitives().map(move |primitive| (world, primitive)))
            .collect();
        let parsed = primitives
            .par_iter()
            .map(|(world, primitive)| {
                parse_primitive(primitive, world, None, &fixed, &gltf, &buffers, path)
            })
            .collect::<Result<Vec<_>>>()?;
        Ok(parsed.into_iter().flatten().collect())
    };
    let mut meshes = read_drawn(&gltf, &world, &driven, &weighted, &skins, &buffers, path)?;
    let collision = merge_collision(&read_collision()?);
    let points = named_points(&gltf, &world);
    let lights = punctual_lights(&gltf, &world, path);

    for material in gltf.materials() {
        for dropped in dropped_material_features(&material) {
            eprintln!(
                "yeschef: {}: material {:?}: {dropped}",
                path.display(),
                material.name().unwrap_or_default()
            );
        }
    }

    let images = decode_images(&gltf, &buffers, base, path, &mut meshes);
    let nodes = if animations.is_empty() && joints.is_empty() {
        Vec::new()
    } else {
        node_table(&gltf, &parent)
    };
    Ok(Model {
        images,
        meshes,
        collision,
        points,
        lights,
        nodes,
        animations,
        joints,
    })
}

/// What a material asks for that the importer does not draw, one message
/// each.
fn dropped_material_features(material: &gltf::Material) -> Vec<String> {
    let pbr = material.pbr_metallic_roughness();
    let infos = [
        pbr.base_color_texture(),
        pbr.metallic_roughness_texture(),
        material.emissive_texture(),
    ];
    let tex_coords = infos
        .iter()
        .flatten()
        .map(|info| info.tex_coord())
        .chain(material.normal_texture().map(|t| t.tex_coord()))
        .chain(material.occlusion_texture().map(|t| t.tex_coord()));

    let mut dropped = Vec::new();
    let mut sets: Vec<u32> = tex_coords.filter(|&set| set != 0).collect();
    sets.sort_unstable();
    sets.dedup();
    for set in sets {
        dropped.push(format!("texCoord {set} is read as texCoord 0"));
    }
    dropped
}

fn is_collision(node: &gltf::Node) -> bool {
    node.name()
        .is_some_and(|name| name.ends_with(COLLISION_SUFFIX))
}

fn merge_collision(meshes: &[Mesh]) -> CollisionMesh {
    let mut merged = CollisionMesh::default();
    for mesh in meshes {
        let first = merged.positions.len() as u32;
        merged
            .positions
            .extend(mesh.vertices.iter().map(|vertex| vertex.position));
        merged
            .indices
            .extend(mesh.indices.iter().map(|index| first + index));
    }
    merged
}

/// Adds the triangles of the drawn meshes to the collision mesh, in world
/// space. A skinned mesh and a mesh that an animation moves are left out,
/// because they do not stay where the vertices are.
pub fn add_drawn_collision(model: &mut Model) {
    for mesh in model
        .meshes
        .iter()
        .filter(|mesh| !mesh.skinned && mesh.driver.is_none())
    {
        let placements = if mesh.instances.is_empty() {
            vec![Mat4::IDENTITY]
        } else {
            mesh.instances.clone()
        };
        for placement in placements {
            let first = model.collision.positions.len() as u32;
            model
                .collision
                .positions
                .extend(mesh.vertices.iter().map(|vertex| {
                    placement
                        .transform_point3(Vec3::from(vertex.position))
                        .to_array()
                }));
            model
                .collision
                .indices
                .extend(mesh.indices.iter().map(|index| first + index));
        }
    }
}

/// The nodes with no mesh and a known `extras.type`. An unknown type is
/// skipped with a message.
fn named_points(gltf: &gltf::Document, world: &[Mat4]) -> Vec<NamedPoint> {
    gltf.nodes()
        .filter(|node| node.mesh().is_none())
        .filter_map(|node| {
            let extras = node.extras().as_ref()?;
            let value: Value = gltf::json::deserialize::from_str(extras.get()).ok()?;
            let name = node.name().unwrap_or_default().to_string();
            let kind = match value.get(POINT_TYPE_KEY)?.as_str()? {
                SPAWN_TYPE => PointKind::Spawn,
                TRIGGER_TYPE => PointKind::Trigger,
                other => {
                    eprintln!(
                        "yeschef: node {name:?} has the unknown point type {other:?}; ignoring"
                    );
                    return None;
                }
            };
            Some(NamedPoint {
                kind,
                name,
                world: world[node.index()],
            })
        })
        .collect()
}

/// The point and spot lights of the nodes. A directional light is skipped
/// with a message, since a scene has one sun and its YAML sets it.
fn punctual_lights(gltf: &gltf::Document, world: &[Mat4], path: &Path) -> Vec<Light> {
    use gltf::khr_lights_punctual::Kind;
    gltf.nodes()
        .filter_map(|node| node.light().map(|light| (node.index(), light)))
        .filter_map(|(node, light)| {
            let (kind, inner_cone_angle, outer_cone_angle) = match light.kind() {
                Kind::Directional => {
                    eprintln!(
                        "yeschef: {}: light {:?}: a directional light is ignored; set the sun in the scene",
                        path.display(),
                        light.name().unwrap_or_default()
                    );
                    return None;
                }
                Kind::Point => (LightKind::Point, 0.0, 0.0),
                Kind::Spot {
                    inner_cone_angle,
                    outer_cone_angle,
                } => (LightKind::Spot, inner_cone_angle, outer_cone_angle),
            };
            Some(Light {
                kind,
                color: light.color(),
                intensity: light.intensity(),
                range: light.range(),
                inner_cone_angle,
                outer_cone_angle,
                world: world[node],
            })
        })
        .collect()
}

/// The matrices a node places its mesh at: its world matrix, or with
/// `EXT_mesh_gpu_instancing` one per instance, applied inside it.
fn placements(
    node: &gltf::Node,
    world: &Mat4,
    document: &gltf::Document,
    buffers: &[Vec<u8>],
) -> Result<Vec<Mat4>> {
    let Some(extension) = node.extension_value(MESH_GPU_INSTANCING) else {
        return Ok(vec![*world]);
    };
    let attributes = extension
        .get("attributes")
        .and_then(Value::as_object)
        .with_context(|| {
            format!(
                "node {}: {MESH_GPU_INSTANCING} has no attributes",
                node.index()
            )
        })?;
    let accessor = |name: &str| {
        attributes
            .get(name)
            .and_then(Value::as_u64)
            .and_then(|index| document.accessors().nth(index as usize))
    };
    let translations = accessor("TRANSLATION")
        .map(|accessor| read_floats::<3>(&accessor, buffers))
        .transpose()?;
    let rotations = accessor("ROTATION")
        .map(|accessor| read_floats::<4>(&accessor, buffers))
        .transpose()?;
    let scales = accessor("SCALE")
        .map(|accessor| read_floats::<3>(&accessor, buffers))
        .transpose()?;
    let count = [
        translations.as_ref().map(Vec::len),
        rotations.as_ref().map(Vec::len),
        scales.as_ref().map(Vec::len),
    ]
    .into_iter()
    .flatten()
    .max()
    .unwrap_or(0);
    let at = |values: &Option<Vec<[f32; 3]>>, i: usize, default: Vec3| {
        values
            .as_ref()
            .map_or(default, |values| Vec3::from(values[i]))
    };
    let lengths_match = [
        translations.as_ref().map(Vec::len),
        rotations.as_ref().map(Vec::len),
        scales.as_ref().map(Vec::len),
    ]
    .into_iter()
    .flatten()
    .all(|len| len == count);
    if !lengths_match {
        bail!(
            "node {}: the instance attributes differ in length",
            node.index()
        );
    }
    Ok((0..count)
        .map(|i| {
            let rotation = rotations.as_ref().map_or(Quat::IDENTITY, |values| {
                Quat::from_array(values[i]).normalize()
            });
            *world
                * Mat4::from_scale_rotation_translation(
                    at(&scales, i, Vec3::ONE),
                    rotation,
                    at(&translations, i, Vec3::ZERO),
                )
        })
        .collect())
}

/// What a primitive does with the weights of its morph targets.
#[derive(Clone, Debug)]
enum MorphWeights {
    /// No animation changes the weights. The targets are added to the
    /// attributes once, here.
    Fixed(Vec<f32>),
    /// A channel drives the weights of `node`. The vertices carry the
    /// offsets, and the weights given are those at rest.
    Animated { node: u32, weights: Vec<f32> },
}

/// The weights of the morph targets that `node` gives its mesh.
fn morph_weights(node: &gltf::Node, mesh: &gltf::Mesh, weighted: &[bool]) -> MorphWeights {
    let mut weights = node
        .weights()
        .or(mesh.weights())
        .unwrap_or_default()
        .to_vec();
    if !weighted[node.index()] {
        return MorphWeights::Fixed(weights);
    }
    weights.resize(morph_target_count(node), 0.0);
    MorphWeights::Animated {
        node: node.index() as u32,
        weights,
    }
}

/// Every drawn mesh. A glTF mesh that several nodes use, or that a node
/// instances, is read once in model space with one matrix per placement. The
/// matrices that mirror get their own copy with the winding flipped, so every
/// instance of a mesh agrees on the winding. A mesh with one placement has its
/// world matrix baked into the vertices. A mesh with a skin is read once per
/// node and is not placed at all.
fn read_drawn(
    document: &gltf::Document,
    world: &[Mat4],
    driven: &[bool],
    weighted: &[bool],
    skins: &[SkinRange],
    buffers: &[Vec<u8>],
    path: &Path,
) -> Result<Vec<Mesh>> {
    let mut by_mesh: IndexMap<(usize, Vec<u32>), Vec<Mat4>> = IndexMap::new();
    let mut moving: Vec<(usize, Mat4, u32, MorphWeights)> = Vec::new();
    let mut skinned: Vec<(usize, SkinRange, MorphWeights)> = Vec::new();
    for node in document.nodes().filter(|node| !is_collision(node)) {
        let Some(mesh) = node.mesh() else {
            continue;
        };
        let morph = morph_weights(&node, &mesh, weighted);
        if let Some(skin) = node.skin() {
            skinned.push((mesh.index(), skins[skin.index()], morph));
            continue;
        }
        let matrices = placements(&node, &world[node.index()], document, buffers)?;
        if driven[node.index()] {
            let driver = node.index() as u32;
            moving.extend(
                matrices
                    .into_iter()
                    .map(|matrix| (mesh.index(), matrix, driver, morph.clone())),
            );
            continue;
        }
        // Nodes that share a mesh share a draw only with the same weights.
        let MorphWeights::Fixed(weights) = morph else {
            unreachable!("a node whose weights a channel drives is driven")
        };
        let key = (mesh.index(), weights.iter().map(|w| w.to_bits()).collect());
        by_mesh.entry(key).or_default().extend(matrices);
    }

    type Job<'a> = (
        gltf::Primitive<'a>,
        Mat4,
        Vec<Mat4>,
        Option<u32>,
        Option<SkinRange>,
        MorphWeights,
    );
    let mut jobs: Vec<Job> = Vec::new();
    for ((index, weights), matrices) in by_mesh {
        let morph = MorphWeights::Fixed(weights.into_iter().map(f32::from_bits).collect());
        let mesh = document.meshes().nth(index).expect("a node names a mesh");
        if let [only] = matrices[..] {
            jobs.extend(
                mesh.primitives()
                    .map(|primitive| (primitive, only, Vec::new(), None, None, morph.clone())),
            );
            continue;
        }
        let (mirrored, upright): (Vec<Mat4>, Vec<Mat4>) = matrices
            .into_iter()
            .partition(|matrix| matrix.determinant() < 0.0);
        let flip = Mat4::from_scale(Vec3::new(-1.0, 1.0, 1.0));
        let groups = [
            (Mat4::IDENTITY, upright),
            (
                flip,
                mirrored.into_iter().map(|matrix| matrix * flip).collect(),
            ),
        ];
        for (bake, instances) in groups {
            if instances.is_empty() {
                continue;
            }
            jobs.extend(mesh.primitives().map(|primitive| {
                (
                    primitive,
                    bake,
                    instances.clone(),
                    None,
                    None,
                    morph.clone(),
                )
            }));
        }
    }
    // A placement an animation moves is its own mesh, so the engine can find
    // its matrix by the mesh. It keeps the winding the same way as above.
    let flip = Mat4::from_scale(Vec3::new(-1.0, 1.0, 1.0));
    for (index, matrix, driver, morph) in moving {
        let mesh = document.meshes().nth(index).expect("a node names a mesh");
        let (bake, matrix) = if matrix.determinant() < 0.0 {
            (flip, matrix * flip)
        } else {
            (Mat4::IDENTITY, matrix)
        };
        jobs.extend(mesh.primitives().map(|primitive| {
            (
                primitive,
                bake,
                vec![matrix],
                Some(driver),
                None,
                morph.clone(),
            )
        }));
    }
    for (index, skin, morph) in skinned {
        let mesh = document.meshes().nth(index).expect("a node names a mesh");
        jobs.extend(mesh.primitives().map(|primitive| {
            (
                primitive,
                Mat4::IDENTITY,
                Vec::new(),
                None,
                Some(skin),
                morph.clone(),
            )
        }));
    }
    let parsed = jobs
        .par_iter()
        .map(|(primitive, bake, instances, driver, skin, morph)| {
            let mesh = parse_primitive(primitive, bake, *skin, morph, document, buffers, path)?;
            Ok(mesh.map(|mesh| Mesh {
                instances: instances.clone(),
                driver: *driver,
                ..mesh
            }))
        })
        .collect::<Result<Vec<_>>>()?;
    Ok(parsed.into_iter().flatten().collect())
}

/// The joints of every skin in one table, and where each skin's run starts.
fn read_skins(
    document: &gltf::Document,
    buffers: &[Vec<u8>],
) -> Result<(Vec<Joint>, Vec<SkinRange>)> {
    let mut joints = Vec::new();
    let mut ranges = Vec::new();
    for skin in document.skins() {
        let nodes: Vec<u32> = skin.joints().map(|node| node.index() as u32).collect();
        let reader = skin.reader(|buffer| buffers.get(buffer.index()).map(Vec::as_slice));
        let matrices: Vec<Mat4> = match reader.read_inverse_bind_matrices() {
            Some(matrices) => matrices.map(|m| Mat4::from_cols_array_2d(&m)).collect(),
            None => vec![Mat4::IDENTITY; nodes.len()],
        };
        if matrices.len() != nodes.len() {
            bail!(
                "skin {} has {} joints and {} inverse bind matrices",
                skin.index(),
                nodes.len(),
                matrices.len()
            );
        }
        ranges.push(SkinRange {
            first: u32::try_from(joints.len()).context("too many joints")?,
            count: nodes.len() as u32,
        });
        joints.extend(nodes.into_iter().zip(matrices).map(|(node, matrix)| Joint {
            node,
            inverse_bind: matrix.to_cols_array(),
        }));
    }
    // A vertex stores a joint as 16 bits.
    if joints.len() > usize::from(u16::MAX) + 1 {
        bail!(
            "the file has {} joints, and 65536 is the most",
            joints.len()
        );
    }
    Ok((joints, ranges))
}

/// Whether a channel drives the morph weights of each node.
fn weighted_nodes(animations: &[Animation], count: usize) -> Vec<bool> {
    let mut weighted = vec![false; count];
    for channel in animations.iter().flat_map(|animation| &animation.channels) {
        if channel.path == ChannelPath::Weights {
            weighted[channel.node as usize] = true;
        }
    }
    weighted
}

/// The parent of every node, by node index.
fn parents(gltf: &gltf::Document) -> Vec<Option<usize>> {
    let mut parent = vec![None; gltf.nodes().len()];
    for node in gltf.nodes() {
        for child in node.children() {
            parent[child.index()] = Some(node.index());
        }
    }
    parent
}

/// World matrix of every node, by node index.
fn world_matrices(gltf: &gltf::Document, parent: &[Option<usize>]) -> Result<Vec<Mat4>> {
    let count = gltf.nodes().len();
    let local: Vec<Mat4> = gltf
        .nodes()
        .map(|node| Mat4::from_cols_array_2d(&node.transform().matrix()))
        .collect();
    (0..count)
        .map(|start| {
            let mut matrix = local[start];
            let mut at = start;
            let mut steps = 0;
            while let Some(up) = parent[at] {
                matrix = local[up] * matrix;
                at = up;
                steps += 1;
                if steps > count {
                    bail!("the node hierarchy has a cycle");
                }
            }
            Ok(matrix)
        })
        .collect()
}

/// The nodes with their transforms at rest.
fn node_table(gltf: &gltf::Document, parent: &[Option<usize>]) -> Vec<Node> {
    gltf.nodes()
        .map(|node| {
            let (translation, rotation, scale) = node.transform().decomposed();
            Node {
                parent: parent[node.index()].map(|up| up as u32),
                translation,
                rotation,
                scale,
            }
        })
        .collect()
}

/// Whether an animation moves each node: it drives the node, or a node above.
fn driven_nodes(animations: &[Animation], parent: &[Option<usize>]) -> Vec<bool> {
    let mut targeted = vec![false; parent.len()];
    for channel in animations.iter().flat_map(|animation| &animation.channels) {
        targeted[channel.node as usize] = true;
    }
    (0..parent.len())
        .map(|start| {
            let mut at = Some(start);
            let mut steps = 0;
            while let Some(node) = at {
                if targeted[node] {
                    return true;
                }
                at = parent[node];
                steps += 1;
                if steps > parent.len() {
                    // `world_matrices` reports the cycle.
                    return false;
                }
            }
            false
        })
        .collect()
}

/// The number of morph targets of the mesh of a node, 0 for none.
fn morph_target_count(node: &gltf::Node) -> usize {
    node.mesh()
        .and_then(|mesh| mesh.primitives().next())
        .map_or(0, |primitive| primitive.morph_targets().len())
}

/// The clips of the file. A channel for morph target weights is dropped with a
/// message when its mesh has no targets or more than `MAX_MORPH_TARGETS`, and
/// so is a clip that has no channel left.
fn read_animations(
    gltf: &gltf::Document,
    buffers: &[Vec<u8>],
    path: &Path,
) -> Result<Vec<Animation>> {
    let mut clips = Vec::new();
    for animation in gltf.animations() {
        let name = animation
            .name()
            .map_or_else(|| format!("animation{}", animation.index()), str::to_string);
        let mut channels = Vec::new();
        for channel in animation.channels() {
            let node = channel.target().node().index() as u32;
            let reader = channel.reader(|buffer| Some(&buffers[buffer.index()]));
            let times: Vec<f32> = reader
                .read_inputs()
                .with_context(|| format!("animation {name:?}: a channel has no times"))?
                .collect();
            let (path_kind, values, width) = match reader.read_outputs() {
                Some(ReadOutputs::Translations(values)) => (
                    ChannelPath::Translation,
                    values.flatten().collect::<Vec<f32>>(),
                    3,
                ),
                Some(ReadOutputs::Rotations(values)) => (
                    ChannelPath::Rotation,
                    values.into_f32().flatten().collect::<Vec<f32>>(),
                    4,
                ),
                Some(ReadOutputs::Scales(values)) => (
                    ChannelPath::Scale,
                    values.flatten().collect::<Vec<f32>>(),
                    3,
                ),
                Some(ReadOutputs::MorphTargetWeights(values)) => {
                    let targets = morph_target_count(&channel.target().node());
                    if targets == 0 || targets > MAX_MORPH_TARGETS {
                        eprintln!(
                            "yeschef: {}: animation {name:?}: weights for {targets} morph targets are not supported, the most is {MAX_MORPH_TARGETS}; ignoring",
                            path.display()
                        );
                        continue;
                    }
                    (
                        ChannelPath::Weights,
                        values.into_f32().collect::<Vec<f32>>(),
                        targets,
                    )
                }
                None => bail!("animation {name:?}: a channel has no values"),
            };
            let interpolation = match channel.sampler().interpolation() {
                gltf::animation::Interpolation::Step => Interpolation::Step,
                gltf::animation::Interpolation::Linear => Interpolation::Linear,
                gltf::animation::Interpolation::CubicSpline => Interpolation::CubicSpline,
            };
            let per_key = match interpolation {
                Interpolation::CubicSpline => 3 * width,
                _ => width,
            };
            if times.is_empty() || values.len() != times.len() * per_key {
                bail!(
                    "animation {name:?}: a channel has {} times and {} values",
                    times.len(),
                    values.len()
                );
            }
            if interpolation == Interpolation::CubicSpline && times.len() < 2 {
                bail!("animation {name:?}: a cubic spline needs two keys");
            }
            channels.push(Channel {
                node,
                path: path_kind,
                interpolation,
                times,
                values,
                width: width as u32,
            });
        }
        if channels.is_empty() {
            continue;
        }
        let duration = channels
            .iter()
            .filter_map(|channel| channel.times.last().copied())
            .fold(0.0, f32::max);
        clips.push(Animation {
            name,
            duration,
            channels,
        });
    }
    Ok(clips)
}

fn read_uri(uri: &str, base: &Path) -> Result<Vec<u8>> {
    if let Some(rest) = uri.strip_prefix("data:") {
        let (header, data) = rest.split_once(',').context("malformed data URI")?;
        if !header.ends_with(";base64") {
            bail!("a data URI is not base64");
        }
        return base64::engine::general_purpose::STANDARD
            .decode(data)
            .context("malformed base64 data URI");
    }
    let file = base.join(percent_decode(uri));
    read_file(&file)
}

/// Decodes the `%20` style escapes of a URI path.
fn percent_decode(uri: &str) -> String {
    let bytes = uri.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut i = 0;
    while i < bytes.len() {
        let hex = |at: usize| bytes.get(at).and_then(|&b| char::from(b).to_digit(16));
        match (bytes[i], hex(i + 1), hex(i + 2)) {
            (b'%', Some(high), Some(low)) => {
                out.push((high * 16 + low) as u8);
                i += 3;
            }
            (byte, ..) => {
                out.push(byte);
                i += 1;
            }
        }
    }
    String::from_utf8_lossy(&out).into_owned()
}

/// An image a mesh uses, and the texture transform of the view.
struct View {
    image: u32,
    uv: UvTransform,
}

fn view(texture: gltf::Texture, transform: Option<&Value>) -> View {
    let sampler = texture.sampler();
    View {
        image: texture.source().index() as u32,
        uv: UvTransform {
            wrap_s: wrap_mode(sampler.wrap_s()),
            wrap_t: wrap_mode(sampler.wrap_t()),
            ..uv_transform(transform)
        },
    }
}

fn wrap_mode(wrap: gltf::texture::WrappingMode) -> u8 {
    match wrap {
        gltf::texture::WrappingMode::Repeat => WRAP_REPEAT,
        gltf::texture::WrappingMode::MirroredRepeat => WRAP_MIRRORED_REPEAT,
        gltf::texture::WrappingMode::ClampToEdge => WRAP_CLAMP_TO_EDGE,
    }
}

fn pair(value: Option<&Value>, default: [f32; 2]) -> [f32; 2] {
    let number = |i: usize| value?.get(i)?.as_f64().map(|v| v as f32);
    [
        number(0).unwrap_or(default[0]),
        number(1).unwrap_or(default[1]),
    ]
}

/// KHR_texture_transform offset, rotation and scale.
fn uv_transform(transform: Option<&Value>) -> UvTransform {
    let Some(transform) = transform else {
        return IDENTITY;
    };
    UvTransform {
        offset: pair(transform.get("offset"), IDENTITY.offset),
        scale: pair(transform.get("scale"), IDENTITY.scale),
        rotation: transform
            .get("rotation")
            .and_then(Value::as_f64)
            .map_or(IDENTITY.rotation, |rotation| rotation as f32),
        ..IDENTITY
    }
}

/// Reads an attribute of any component type as floats. A normalized integer
/// maps to 0..1 or -1..1, as `KHR_mesh_quantization` and the glTF accessor
/// rules say. The `gltf` crate's own attribute readers take `f32` only.
fn read_floats<const N: usize>(
    accessor: &gltf::Accessor,
    buffers: &[Vec<u8>],
) -> Result<Vec<[f32; N]>>
where
    [i8; N]: gltf::accessor::Item + Copy,
    [u8; N]: gltf::accessor::Item + Copy,
    [i16; N]: gltf::accessor::Item + Copy,
    [u16; N]: gltf::accessor::Item + Copy,
    [f32; N]: gltf::accessor::Item + Copy,
{
    use gltf::accessor::DataType;
    fn gather<T, const N: usize>(
        accessor: &gltf::Accessor,
        buffers: &[Vec<u8>],
        convert: impl Fn(T) -> f32,
    ) -> Result<Vec<[f32; N]>>
    where
        [T; N]: gltf::accessor::Item + Copy,
    {
        let iter = gltf::accessor::Iter::<[T; N]>::new(accessor.clone(), |buffer| {
            buffers.get(buffer.index()).map(Vec::as_slice)
        })
        .context("an attribute has no data")?;
        Ok(iter.map(|value| value.map(&convert)).collect())
    }

    let normalized = accessor.normalized();
    match accessor.data_type() {
        DataType::I8 => gather::<i8, N>(accessor, buffers, |v| {
            if normalized {
                (f32::from(v) / 127.0).max(-1.0)
            } else {
                f32::from(v)
            }
        }),
        DataType::U8 => gather::<u8, N>(accessor, buffers, |v| {
            if normalized {
                f32::from(v) / 255.0
            } else {
                f32::from(v)
            }
        }),
        DataType::I16 => gather::<i16, N>(accessor, buffers, |v| {
            if normalized {
                (f32::from(v) / 32767.0).max(-1.0)
            } else {
                f32::from(v)
            }
        }),
        DataType::U16 => gather::<u16, N>(accessor, buffers, |v| {
            if normalized {
                f32::from(v) / 65535.0
            } else {
                f32::from(v)
            }
        }),
        DataType::F32 => gather::<f32, N>(accessor, buffers, |v| v),
        DataType::U32 => bail!("an attribute has 32 bit integers"),
    }
}

/// `COLOR_0` as RGBA. A vec3 color has an alpha of 1.
fn read_colors(accessor: &gltf::Accessor, buffers: &[Vec<u8>]) -> Result<Vec<[f32; 4]>> {
    match accessor.dimensions() {
        gltf::accessor::Dimensions::Vec3 => Ok(read_floats::<3>(accessor, buffers)?
            .into_iter()
            .map(|[r, g, b]| [r, g, b, 1.0])
            .collect()),
        gltf::accessor::Dimensions::Vec4 => read_floats::<4>(accessor, buffers),
        other => bail!("COLOR_0 is {other:?}, not a vec3 or vec4"),
    }
}

/// Checks an attribute against the position count.
fn attribute<T>(values: Option<Vec<T>>, count: usize, what: &str) -> Result<Option<Vec<T>>> {
    match values {
        Some(values) if values.len() != count => {
            bail!("{what} has {} entries for {count} vertices", values.len())
        }
        values => Ok(values),
    }
}

/// Reads the joints and weights of a primitive that a skin moves. The joint
/// indices become indices into the model's table, and the weights add up to 1.
fn apply_skin(
    vertices: &mut [Vertex],
    joints: Option<Vec<[u16; 4]>>,
    weights: Option<Vec<[f32; 4]>>,
    skin: SkinRange,
    path: &Path,
) -> Result<()> {
    let (Some(joints), Some(weights)) = (joints, weights) else {
        // No joints or no weights: nothing moves the vertices.
        return Ok(());
    };
    if joints.len() != vertices.len() || weights.len() != vertices.len() {
        bail!(
            "{}: JOINTS_0 has {} entries and WEIGHTS_0 {} for {} vertices",
            path.display(),
            joints.len(),
            weights.len(),
            vertices.len()
        );
    }
    for ((vertex, joints), weights) in vertices.iter_mut().zip(joints).zip(weights) {
        let sum: f32 = weights.iter().sum();
        if sum.is_nan() || sum <= 0.0 {
            continue;
        }
        for i in 0..4 {
            let weight = weights[i] / sum;
            if weight.is_nan() || weight <= 0.0 {
                continue;
            }
            if u32::from(joints[i]) >= skin.count {
                bail!(
                    "{}: a vertex uses joint {} of a skin with {}",
                    path.display(),
                    joints[i],
                    skin.count
                );
            }
            vertex.joints[i] = (skin.first + u32::from(joints[i])) as u16;
            vertex.weights[i] = weight;
        }
    }
    Ok(())
}

fn parse_primitive(
    primitive: &gltf::Primitive,
    world: &Mat4,
    skin: Option<SkinRange>,
    morph: &MorphWeights,
    document: &gltf::Document,
    buffers: &[Vec<u8>],
    path: &Path,
) -> Result<Option<Mesh>> {
    if primitive.mode() != gltf::mesh::Mode::Triangles {
        eprintln!(
            "yeschef: {}: a primitive that is not a triangle list is skipped",
            path.display()
        );
        return Ok(None);
    }
    use gltf::Semantic;
    let reader = primitive.reader(|buffer| buffers.get(buffer.index()).map(Vec::as_slice));
    let Some(mut positions) = primitive
        .get(&Semantic::Positions)
        .map(|accessor| read_floats::<3>(&accessor, buffers))
        .transpose()?
    else {
        return Ok(None);
    };
    let count = positions.len();

    let normals = primitive
        .get(&Semantic::Normals)
        .map(|accessor| read_floats::<3>(&accessor, buffers))
        .transpose()?;
    let tangents = primitive
        .get(&Semantic::Tangents)
        .map(|accessor| read_floats::<4>(&accessor, buffers))
        .transpose()?;
    let tex_coords = primitive
        .get(&Semantic::TexCoords(0))
        .map(|accessor| read_floats::<2>(&accessor, buffers))
        .transpose()?;
    let colors = primitive
        .get(&Semantic::Colors(0))
        .map(|accessor| read_colors(&accessor, buffers))
        .transpose()?;
    let mut normals = attribute(normals, count, "NORMAL")?;
    let colors = attribute(colors, count, "COLOR_0")?;
    let mut tangents = attribute(tangents, count, "TANGENT")?;
    if let MorphWeights::Fixed(weights) = morph {
        apply_morph_weights(
            primitive,
            weights,
            &mut positions,
            normals.as_deref_mut(),
            tangents.as_deref_mut(),
            buffers,
        )?;
    }
    let tex_coords = attribute(tex_coords, count, "TEXCOORD_0")?;

    let mut indices: Vec<u32> = match reader.read_indices() {
        Some(indices) => indices.into_u32().collect(),
        None => (0..count as u32).collect(),
    };
    indices.truncate(indices.len() / 3 * 3);
    if indices.iter().any(|&index| index as usize >= count) {
        bail!("{}: an index is past the last vertex", path.display());
    }

    // A mirror turns the triangles inside out, and the bitangent with them.
    let mirrored = world.determinant() < 0.0;
    if mirrored {
        for triangle in indices.as_chunks_mut::<3>().0 {
            triangle.swap(1, 2);
        }
    }
    let normal_matrix = Mat3::from_mat4(*world).inverse().transpose();
    let tangent_matrix = Mat3::from_mat4(*world);

    let mut vertices: Vec<Vertex> = (0..count)
        .map(|i| {
            let mut vertex = Vertex {
                position: world.transform_point3(Vec3::from(positions[i])).to_array(),
                ..Vertex::default()
            };
            if let Some(coords) = &tex_coords {
                vertex.tex_coords = coords[i];
            }
            if let Some(colors) = &colors {
                vertex.color = colors[i];
            }
            if let Some(normals) = &normals {
                vertex.normal = (normal_matrix * Vec3::from(normals[i]))
                    .normalize_or_zero()
                    .to_array();
            }
            if let (Some(tangents), Some(_)) = (&tangents, &normals) {
                let [x, y, z, w] = tangents[i];
                let w = if mirrored { -w } else { w };
                let direction = (tangent_matrix * Vec3::new(x, y, z)).normalize_or_zero();
                vertex.tangent = direction.extend(w).to_array();
            }
            vertex
        })
        .collect();

    if let MorphWeights::Animated { weights, .. } = morph {
        let has_normals = normals.is_some();
        apply_morph_offsets(
            primitive,
            weights.len(),
            (world, &normal_matrix),
            has_normals,
            &mut vertices,
            buffers,
            path,
        )?;
    }

    if let Some(skin) = skin {
        let joints = reader
            .read_joints(0)
            .map(|joints| joints.into_u16().collect());
        let weights = reader
            .read_weights(0)
            .map(|weights| weights.into_f32().collect());
        apply_skin(&mut vertices, joints, weights, skin, path)?;
        if primitive.get(&Semantic::Joints(1)).is_some() {
            eprintln!(
                "yeschef: {}: JOINTS_1 is dropped, at most 4 joints move a vertex",
                path.display()
            );
        }
    }

    if normals.is_none() {
        // A flat normal per corner, which needs the vertices unwelded.
        vertices = indices.iter().map(|&i| vertices[i as usize]).collect();
        indices = (0..vertices.len() as u32).collect();
        for triangle in vertices.as_chunks_mut::<3>().0 {
            let edge = |a: usize, b: usize| {
                Vec3::from(triangle[b].position) - Vec3::from(triangle[a].position)
            };
            let normal = edge(0, 1).cross(edge(0, 2)).normalize_or_zero().to_array();
            for vertex in triangle {
                vertex.normal = normal;
            }
        }
    }

    // glTF ignores authored tangents when normals are missing, since they
    // were built against normals the file does not have.
    let mut mesh = Mesh {
        vertices,
        indices,
        needs_tangents: tangents.is_none() || normals.is_none(),
        skinned: skin.is_some(),
        ..Mesh::default()
    };
    if let MorphWeights::Animated { node, weights } = morph {
        mesh.morph_node = Some(*node);
        mesh.morph_weights.clone_from(weights);
    }
    apply_material(&mut mesh, &primitive.material(), document);
    Ok(Some(mesh))
}

/// The offsets of one attribute of a morph target, one per vertex.
fn read_morph_deltas(
    accessor: Option<gltf::Accessor>,
    count: usize,
    what: &str,
    buffers: &[Vec<u8>],
) -> Result<Option<Vec<[f32; 3]>>> {
    let Some(accessor) = accessor else {
        return Ok(None);
    };
    let deltas = read_floats::<3>(&accessor, buffers)?;
    if deltas.len() != count {
        bail!(
            "a morph target has {} {what} for {count} vertices",
            deltas.len()
        );
    }
    Ok(Some(deltas))
}

/// Adds the morph targets of a primitive, each times its weight, to the
/// attributes. This is how a mesh looks when no animation changes the weights.
/// A target moves the position, the normal and the tangent direction.
fn apply_morph_weights(
    primitive: &gltf::Primitive,
    weights: &[f32],
    positions: &mut [[f32; 3]],
    mut normals: Option<&mut [[f32; 3]]>,
    mut tangents: Option<&mut [[f32; 4]]>,
    buffers: &[Vec<u8>],
) -> Result<()> {
    let count = positions.len();
    for (target, &weight) in primitive.morph_targets().zip(weights) {
        if weight == 0.0 {
            continue;
        }
        let moves = read_morph_deltas(target.positions(), count, "positions", buffers)?;
        for (position, delta) in positions.iter_mut().zip(moves.iter().flatten()) {
            for axis in 0..3 {
                position[axis] += delta[axis] * weight;
            }
        }
        if let Some(normals) = normals.as_deref_mut() {
            let moves = read_morph_deltas(target.normals(), count, "normals", buffers)?;
            for (normal, delta) in normals.iter_mut().zip(moves.iter().flatten()) {
                for axis in 0..3 {
                    normal[axis] += delta[axis] * weight;
                }
            }
        }
        if let Some(tangents) = tangents.as_deref_mut() {
            let moves = read_morph_deltas(target.tangents(), count, "tangents", buffers)?;
            for (tangent, delta) in tangents.iter_mut().zip(moves.iter().flatten()) {
                for axis in 0..3 {
                    tangent[axis] += delta[axis] * weight;
                }
            }
        }
    }
    Ok(())
}

/// Stores what each morph target adds to each vertex, in the space the
/// vertices are in. The targets move the tangents too, but the tangent offsets
/// are not kept: the shader keeps the tangent as it is.
fn apply_morph_offsets(
    primitive: &gltf::Primitive,
    weights: usize,
    (world, normal_matrix): (&Mat4, &Mat3),
    has_normals: bool,
    vertices: &mut [Vertex],
    buffers: &[Vec<u8>],
    path: &Path,
) -> Result<()> {
    let count = vertices.len();
    if primitive.morph_targets().len() != weights {
        bail!(
            "{}: a primitive has {} morph targets and its mesh {weights} weights",
            path.display(),
            primitive.morph_targets().len()
        );
    }
    for (index, target) in primitive.morph_targets().enumerate() {
        let moves = read_morph_deltas(target.positions(), count, "positions", buffers)?;
        for (vertex, delta) in vertices.iter_mut().zip(moves.iter().flatten()) {
            vertex.morph[index].position = world.transform_vector3(Vec3::from(*delta)).to_array();
        }
        if has_normals {
            let moves = read_morph_deltas(target.normals(), count, "normals", buffers)?;
            for (vertex, delta) in vertices.iter_mut().zip(moves.iter().flatten()) {
                vertex.morph[index].normal = (*normal_matrix * Vec3::from(*delta)).to_array();
            }
        }
        if target.tangents().is_some() {
            eprintln!(
                "yeschef: {}: a morph target's tangent offsets are ignored while its weights are animated",
                path.display()
            );
        }
    }
    Ok(())
}

/// Copies the material into the mesh. `mesh.textures` holds glTF image
/// indices until `decode_images` replaces them.
fn apply_material(mesh: &mut Mesh, material: &gltf::Material, document: &gltf::Document) {
    if material.index().is_none() {
        return;
    }
    let pbr = material.pbr_metallic_roughness();
    let texture_view = |info: Option<gltf::texture::Info>| {
        info.map(|info| view(info.texture(), info.extension_value(TEXTURE_TRANSFORM)))
    };
    let albedo = texture_view(pbr.base_color_texture());
    let metallic_roughness = texture_view(pbr.metallic_roughness_texture());
    let emissive = texture_view(material.emissive_texture());
    let normal = material
        .normal_texture()
        .map(|t| view(t.texture(), t.extension_value(TEXTURE_TRANSFORM)));
    let occlusion = material
        .occlusion_texture()
        .map(|t| view(t.texture(), t.extension_value(TEXTURE_TRANSFORM)));

    mesh.base_color_factor = pbr.base_color_factor();
    mesh.metallic_factor = pbr.metallic_factor();
    mesh.roughness_factor = pbr.roughness_factor();
    mesh.double_sided = material.double_sided();
    if material.extension_value(UNLIT).is_some() {
        mesh.shading = Shading::Unlit;
    }
    let strength = material
        .extension_value(EMISSIVE_STRENGTH)
        .and_then(|ext| ext.get("emissiveStrength"))
        .and_then(Value::as_f64)
        .unwrap_or(1.0) as f32;
    mesh.emissive_factor = material.emissive_factor().map(|channel| channel * strength);
    mesh.normal_scale = material.normal_texture().map_or(1.0, |t| t.scale());
    mesh.occlusion_strength = material.occlusion_texture().map_or(1.0, |t| t.strength());
    match material.alpha_mode() {
        gltf::material::AlphaMode::Mask => {
            mesh.alpha_mode = AlphaMode::Mask;
            mesh.alpha_cutoff = material.alpha_cutoff().unwrap_or(0.5);
        }
        gltf::material::AlphaMode::Blend => mesh.alpha_mode = AlphaMode::Blend,
        gltf::material::AlphaMode::Opaque => {}
    }

    if let Some(coat) = material.extension_value(CLEARCOAT) {
        let factor = |key| coat.get(key).and_then(Value::as_f64).unwrap_or(0.0) as f32;
        mesh.clearcoat_factor = factor("clearcoatFactor");
        mesh.clearcoat_roughness_factor = factor("clearcoatRoughnessFactor");
    }

    let mut transmission = None;
    if let Some(ext) = material.extension_value(DIFFUSE_TRANSMISSION) {
        let number = |key: &str, default: f64| {
            ext.get(key).and_then(Value::as_f64).unwrap_or(default) as f32
        };
        let color = ext.get("diffuseTransmissionColorFactor");
        let channel = |i: usize| {
            color
                .and_then(|c| c.get(i))
                .and_then(Value::as_f64)
                .unwrap_or(1.0) as f32
        };
        mesh.diffuse_transmission = [
            channel(0),
            channel(1),
            channel(2),
            number("diffuseTransmissionFactor", 0.0),
        ];
        let map = ext.get("diffuseTransmissionTexture");
        let texture = map
            .and_then(|map| map.get("index"))
            .and_then(Value::as_u64)
            .and_then(|index| document.textures().nth(index as usize));
        transmission = texture.map(|texture| {
            let transform = map
                .and_then(|map| map.get("extensions"))
                .and_then(|extensions| extensions.get(TEXTURE_TRANSFORM));
            view(texture, transform)
        });
    }

    let slots = [
        (&albedo, &mut mesh.uv_transforms.albedo),
        (&normal, &mut mesh.uv_transforms.normal),
        (&occlusion, &mut mesh.uv_transforms.occlusion),
        (&emissive, &mut mesh.uv_transforms.emissive),
        (
            &metallic_roughness,
            &mut mesh.uv_transforms.metallic_roughness,
        ),
        (&transmission, &mut mesh.uv_transforms.diffuse_transmission),
    ];
    let mut images = mesh.textures.slots_mut();
    for ((view, uv), image) in slots.into_iter().zip(&mut images) {
        if let Some(view) = view {
            **image = Some(view.image);
            *uv = view.uv;
        }
    }
}

/// Decodes the images the meshes use, side by side, and points the meshes at
/// their place in the result. An image used twice, even through two glTF
/// image entries, decodes once.
fn decode_images(
    document: &gltf::Document,
    buffers: &[Vec<u8>],
    base: &Path,
    path: &Path,
    meshes: &mut [Mesh],
) -> Vec<Image> {
    let images: Vec<gltf::Image> = document.images().collect();
    let name_of = |image: &gltf::Image| match image.source() {
        gltf::image::Source::View { view, .. } => format!(
            "{}#{}_{}_{}",
            path.display(),
            view.buffer().index(),
            view.offset(),
            view.length()
        ),
        gltf::image::Source::Uri { uri, .. } => format!("{}#{uri}", path.display()),
    };

    // One entry per distinct image, in the order the meshes first use them.
    let mut unique: IndexMap<String, usize> = IndexMap::new();
    let mut name_by_gltf_index: HashMap<u32, String> = HashMap::new();
    for mesh in meshes.iter_mut() {
        for slot in mesh.textures.slots_mut() {
            let Some(index) = *slot else { continue };
            let name = name_by_gltf_index
                .entry(index)
                .or_insert_with(|| name_of(&images[index as usize]))
                .clone();
            unique.entry(name).or_insert(index as usize);
        }
    }

    let unique: Vec<(String, usize)> = unique.into_iter().collect();
    let decoded: Vec<Option<Image>> = unique
        .par_iter()
        .map(
            |(name, index)| match load_image(&images[*index], buffers, base) {
                Ok(rgba) => Some(Image {
                    name: name.clone(),
                    rgba,
                }),
                Err(error) => {
                    eprintln!("yeschef: {name}: {error:#}");
                    None
                }
            },
        )
        .collect();

    // Where each name lands once the failures are gone.
    let kept: Vec<Image> = decoded.into_iter().flatten().collect();
    let placed: HashMap<&str, u32> = kept
        .iter()
        .enumerate()
        .map(|(place, image)| (image.name.as_str(), place as u32))
        .collect();
    for mesh in meshes.iter_mut() {
        for slot in mesh.textures.slots_mut() {
            if let Some(index) = *slot {
                *slot = placed.get(name_by_gltf_index[&index].as_str()).copied();
            }
        }
    }
    kept
}

fn load_image(image: &gltf::Image, buffers: &[Vec<u8>], base: &Path) -> Result<Rgba> {
    match image.source() {
        gltf::image::Source::View { view, .. } => {
            let buffer = buffers
                .get(view.buffer().index())
                .context("the image is in a missing buffer")?;
            let bytes = buffer
                .get(view.offset()..view.offset() + view.length())
                .context("the image is past the end of its buffer")?;
            image::decode(bytes)
        }
        gltf::image::Source::Uri { uri, .. } => image::decode(&read_uri(uri, base)?),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use base64::engine::general_purpose::STANDARD;

    fn floats(values: &[f32]) -> Vec<u8> {
        values.iter().flat_map(|v| v.to_le_bytes()).collect()
    }

    fn data_uri(bytes: &[u8]) -> String {
        format!(
            "data:application/octet-stream;base64,{}",
            STANDARD.encode(bytes)
        )
    }

    fn png_bytes(width: u32, height: u32, rgba: &[u8]) -> Vec<u8> {
        let mut out = Vec::new();
        let mut encoder = png::Encoder::new(&mut out, width, height);
        encoder.set_color(png::ColorType::Rgba);
        encoder.set_depth(png::BitDepth::Eight);
        encoder
            .write_header()
            .unwrap()
            .write_image_data(rgba)
            .unwrap();
        out
    }

    /// One triangle at (0,0,0) (1,0,0) (0,1,0).
    const TRIANGLE: [f32; 9] = [0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0];

    fn gltf_json(buffer_uri: &str, extra: &str) -> String {
        format!(
            r#"{{"asset":{{"version":"2.0"}},
            "buffers":[{{"byteLength":36,"uri":"{buffer_uri}"}}],
            "bufferViews":[{{"buffer":0,"byteLength":36}}],
            "accessors":[{{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3",
                "min":[0,0,0],"max":[1,1,0]}}],
            "meshes":[{{"primitives":[{{"attributes":{{"POSITION":0}}{extra}}}]}}],
            "nodes":[{{"mesh":0,"translation":[1,2,3],"scale":[2,2,2]}}],
            "scenes":[{{"nodes":[0]}}],"scene":0}}"#
        )
    }

    fn write(dir: &Path, name: &str, bytes: &[u8]) -> PathBuf {
        let path = dir.join(name);
        std::fs::write(&path, bytes).unwrap();
        path
    }

    #[test]
    fn node_transform_and_flat_normals() {
        let dir = tempfile::tempdir().unwrap();
        let json = gltf_json(&data_uri(&floats(&TRIANGLE)), "");
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        let model = load(&path).unwrap();
        assert_eq!(model.meshes.len(), 1);
        let mesh = &model.meshes[0];
        assert_eq!(mesh.vertices[1].position, [3.0, 2.0, 3.0]);
        assert_eq!(mesh.vertices[2].position, [1.0, 4.0, 3.0]);
        assert!(mesh.vertices.iter().all(|v| v.normal == [0.0, 0.0, 1.0]));
        assert_eq!(mesh.indices, [0, 1, 2]);
        assert!(mesh.needs_tangents);
        // No material, so the mesh defaults apply.
        assert_eq!(mesh.roughness_factor, 0.5);
    }

    #[test]
    fn lines_are_skipped() {
        let dir = tempfile::tempdir().unwrap();
        let json = gltf_json(&data_uri(&floats(&TRIANGLE)), r#","mode":1"#);
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        assert!(load(&path).unwrap().meshes.is_empty());
    }

    #[test]
    fn index_past_the_end_is_an_error() {
        let dir = tempfile::tempdir().unwrap();
        let mut bytes = floats(&TRIANGLE);
        bytes.extend([0u16, 1, 7].iter().flat_map(|v| v.to_le_bytes()));
        let json = format!(
            r#"{{"asset":{{"version":"2.0"}},
            "buffers":[{{"byteLength":42,"uri":"{}"}}],
            "bufferViews":[{{"buffer":0,"byteLength":36}},{{"buffer":0,"byteOffset":36,"byteLength":6}}],
            "accessors":[
              {{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}},
              {{"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}}],
            "meshes":[{{"primitives":[{{"attributes":{{"POSITION":0}},"indices":1}}]}}],
            "nodes":[{{"mesh":0}}]}}"#,
            data_uri(&bytes)
        );
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        assert!(load(&path).is_err());
    }

    #[test]
    fn images_decode_once_and_failures_drop() {
        let dir = tempfile::tempdir().unwrap();
        let good = png_bytes(2, 1, &[255, 0, 0, 255, 0, 255, 0, 255]);
        let json = format!(
            r#"{{"asset":{{"version":"2.0"}},
            "buffers":[{{"byteLength":36,"uri":"{}"}}],
            "bufferViews":[{{"buffer":0,"byteLength":36}}],
            "accessors":[{{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3",
                "min":[0,0,0],"max":[1,1,0]}}],
            "images":[{{"uri":"tex.png"}},{{"uri":"tex.png"}},{{"uri":"bad.png"}}],
            "samplers":[{{"wrapS":33071,"wrapT":33648}}],
            "textures":[{{"source":0,"sampler":0}},{{"source":1}},{{"source":2}}],
            "materials":[
              {{"pbrMetallicRoughness":{{"baseColorTexture":{{"index":0,
                  "extensions":{{"KHR_texture_transform":{{"offset":[0.5,0.25],"scale":[2,3],"rotation":0.5}}}}}},
                 "metallicFactor":0.25}},
               "alphaMode":"MASK","doubleSided":true,
               "emissiveTexture":{{"index":2}}}},
              {{"normalTexture":{{"index":1}},
               "extensions":{{"KHR_materials_clearcoat":{{"clearcoatFactor":0.75}},
                 "KHR_materials_diffuse_transmission":{{"diffuseTransmissionFactor":0.5,
                   "diffuseTransmissionColorFactor":[0.1,0.2,0.3]}}}}}}],
            "meshes":[{{"primitives":[
              {{"attributes":{{"POSITION":0}},"material":0}},
              {{"attributes":{{"POSITION":0}},"material":1}}]}}],
            "nodes":[{{"mesh":0}}]}}"#,
            data_uri(&floats(&TRIANGLE))
        );
        write(dir.path(), "tex.png", &good);
        write(dir.path(), "bad.png", b"not an image");
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        let model = load(&path).unwrap();

        // tex.png is listed twice and decodes once. bad.png is gone.
        assert_eq!(model.images.len(), 1);
        assert_eq!(
            (model.images[0].rgba.width, model.images[0].rgba.height),
            (2, 1)
        );
        let [first, second] = &model.meshes[..] else {
            panic!("two meshes")
        };
        assert_eq!(first.textures.albedo, Some(0));
        assert_eq!(first.textures.emissive, None);
        assert_eq!(second.textures.normal, Some(0));
        assert_eq!(first.uv_transforms.albedo.offset, [0.5, 0.25]);
        assert_eq!(first.uv_transforms.albedo.scale, [2.0, 3.0]);
        assert_eq!(first.uv_transforms.albedo.rotation, 0.5);
        assert_eq!(first.uv_transforms.albedo.wrap_s, WRAP_CLAMP_TO_EDGE);
        assert_eq!(first.uv_transforms.albedo.wrap_t, WRAP_MIRRORED_REPEAT);
        assert_eq!(second.uv_transforms.normal.wrap_s, WRAP_REPEAT);
        assert_eq!(first.uv_transforms.normal, IDENTITY);
        assert_eq!(first.metallic_factor, 0.25);
        assert_eq!(first.alpha_mode, AlphaMode::Mask);
        assert_eq!(first.alpha_cutoff, 0.5);
        assert!(first.double_sided);
        assert_eq!(second.clearcoat_factor, 0.75);
        assert_eq!(second.diffuse_transmission, [0.1, 0.2, 0.3, 0.5]);
    }

    #[test]
    fn glb_binary_chunk_and_authored_tangents() {
        let mut bin = floats(&TRIANGLE);
        bin.extend(floats(&[0.0, 0.0, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 1.0]));
        bin.extend(floats(&[
            1.0, 0.0, 0.0, -1.0, 1.0, 0.0, 0.0, -1.0, 1.0, 0.0, 0.0, -1.0,
        ]));
        let json = format!(
            r#"{{"asset":{{"version":"2.0"}},
            "buffers":[{{"byteLength":{}}}],
            "bufferViews":[{{"buffer":0,"byteLength":36}},
              {{"buffer":0,"byteOffset":36,"byteLength":36}},
              {{"buffer":0,"byteOffset":72,"byteLength":48}}],
            "accessors":[
              {{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}},
              {{"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"}},
              {{"bufferView":2,"componentType":5126,"count":3,"type":"VEC4"}}],
            "meshes":[{{"primitives":[{{"attributes":{{"POSITION":0,"NORMAL":1,"TANGENT":2}}}}]}}],
            "nodes":[{{"mesh":0}}]}}"#,
            bin.len()
        );
        let mut json = json.into_bytes();
        while json.len() % 4 != 0 {
            json.push(b' ');
        }
        let total = 12 + 8 + json.len() + 8 + bin.len();
        let mut glb = Vec::new();
        glb.extend(b"glTF");
        glb.extend(2u32.to_le_bytes());
        glb.extend((total as u32).to_le_bytes());
        glb.extend((json.len() as u32).to_le_bytes());
        glb.extend(b"JSON");
        glb.extend(&json);
        glb.extend((bin.len() as u32).to_le_bytes());
        glb.extend(b"BIN\0");
        glb.extend(&bin);

        let dir = tempfile::tempdir().unwrap();
        let path = write(dir.path(), "a.glb", &glb);
        let model = load(&path).unwrap();
        let mesh = &model.meshes[0];
        assert!(!mesh.needs_tangents);
        assert_eq!(mesh.vertices[0].normal, [0.0, 0.0, 1.0]);
        assert_eq!(mesh.vertices[0].tangent, [1.0, 0.0, 0.0, -1.0]);
        assert_eq!(mesh.vertices.len(), 3);
    }

    #[test]
    fn dependencies_skip_data_uris_and_decode_names() {
        let dir = tempfile::tempdir().unwrap();
        let json = r#"{"asset":{"version":"2.0"},
            "buffers":[{"byteLength":4,"uri":"data:application/octet-stream;base64,AAAAAA=="},
                       {"byteLength":4,"uri":"geometry.bin"}],
            "images":[{"uri":"my%20tex.png"},{"uri":"data:image/png;base64,AAAA"}]}"#;
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        assert_eq!(
            dependencies(&path),
            [
                dir.path().join("geometry.bin"),
                dir.path().join("my tex.png")
            ]
        );
        assert!(dependencies(&dir.path().join("missing.gltf")).is_empty());
    }

    /// Positions as i16 and normals as normalized i8, which
    /// `KHR_mesh_quantization` allows and the `gltf` crate does not read.
    #[test]
    fn quantized_attributes() {
        let mut bin: Vec<u8> = [0i16, 0, 0, 0, 0, 2, 0, 0, 2, 0, 0, 0]
            .iter()
            .flat_map(|v| v.to_le_bytes())
            .collect();
        bin.extend([0i8, 0, 127, 0, 0, 0, 127, 0, 0, 0, 127, 0].map(|v| v as u8));
        let json = format!(
            r#"{{"asset":{{"version":"2.0"}},"extensionsRequired":["KHR_mesh_quantization"],
            "extensionsUsed":["KHR_mesh_quantization"],
            "buffers":[{{"byteLength":{len},"uri":"{uri}"}}],
            "bufferViews":[{{"buffer":0,"byteLength":24,"byteStride":8}},
              {{"buffer":0,"byteOffset":24,"byteLength":12,"byteStride":4}}],
            "accessors":[
              {{"bufferView":0,"componentType":5122,"count":3,"type":"VEC3","min":[0,0,0],"max":[2,2,0]}},
              {{"bufferView":1,"componentType":5120,"normalized":true,"count":3,"type":"VEC3"}}],
            "meshes":[{{"primitives":[{{"attributes":{{"POSITION":0,"NORMAL":1}}}}]}}],
            "nodes":[{{"mesh":0}}]}}"#,
            len = bin.len(),
            uri = data_uri(&bin)
        );
        let dir = tempfile::tempdir().unwrap();
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        let model = load(&path).unwrap();
        let mesh = &model.meshes[0];
        assert_eq!(mesh.vertices[1].position, [0.0, 2.0, 0.0]);
        assert_eq!(mesh.vertices[2].position, [2.0, 0.0, 0.0]);
        assert!(mesh.vertices.iter().all(|v| v.normal == [0.0, 0.0, 1.0]));
        assert!(mesh.needs_tangents);
    }

    #[test]
    fn a_required_extension_that_changes_the_data_is_refused() {
        let json = r#"{"asset":{"version":"2.0"},
            "extensionsRequired":["EXT_meshopt_compression"]}"#;
        let error = parse(json.as_bytes()).err().unwrap();
        assert!(error.to_string().contains("EXT_meshopt_compression"));
    }

    /// A wall, a collision copy of it and a spawn and a trigger point.
    fn world_data_json(buffer_uri: &str, nodes: &str) -> String {
        format!(
            r#"{{"asset":{{"version":"2.0"}},
            "buffers":[{{"byteLength":36,"uri":"{buffer_uri}"}}],
            "bufferViews":[{{"buffer":0,"byteLength":36}}],
            "accessors":[{{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3",
                "min":[0,0,0],"max":[1,1,0]}}],
            "meshes":[{{"primitives":[{{"attributes":{{"POSITION":0}}}}]}}],
            "nodes":[{nodes}]}}"#
        )
    }

    #[test]
    fn collision_nodes_are_not_drawn() {
        let dir = tempfile::tempdir().unwrap();
        let nodes = r#"{"name":"wall","mesh":0},
            {"name":"wall_col","mesh":0,"translation":[1,2,3]}"#;
        let json = world_data_json(&data_uri(&floats(&TRIANGLE)), nodes);
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        let model = load(&path).unwrap();
        assert_eq!(model.meshes.len(), 1);
        assert_eq!(model.collision.indices, [0, 1, 2]);
        assert_eq!(model.collision.positions[1], [2.0, 2.0, 3.0]);
    }

    #[test]
    fn drawn_collision_adds_each_placement_of_a_static_mesh() {
        let mesh = |instances: Vec<Mat4>, skinned: bool| Mesh {
            vertices: TRIANGLE
                .chunks(3)
                .map(|p| Vertex {
                    position: [p[0], p[1], p[2]],
                    ..Vertex::default()
                })
                .collect(),
            indices: vec![0, 1, 2],
            instances,
            skinned,
            ..Mesh::default()
        };
        let moved = Mat4::from_translation(Vec3::new(1.0, 2.0, 3.0));
        let mut model = Model {
            meshes: vec![
                mesh(Vec::new(), false),
                mesh(vec![moved, moved], false),
                mesh(Vec::new(), true),
            ],
            ..Model::default()
        };
        add_drawn_collision(&mut model);
        assert_eq!(model.collision.positions.len(), 9);
        assert_eq!(model.collision.indices, [0, 1, 2, 3, 4, 5, 6, 7, 8]);
        assert_eq!(model.collision.positions[4], [2.0, 2.0, 3.0]);
    }

    #[test]
    fn collision_meshes_merge_with_offset_indices() {
        let dir = tempfile::tempdir().unwrap();
        let nodes = r#"{"name":"a_col","mesh":0},{"name":"b_col","mesh":0}"#;
        let json = world_data_json(&data_uri(&floats(&TRIANGLE)), nodes);
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        let model = load(&path).unwrap();
        assert!(model.meshes.is_empty());
        assert_eq!(model.collision.positions.len(), 6);
        assert_eq!(model.collision.indices, [0, 1, 2, 3, 4, 5]);
    }

    #[test]
    fn point_and_spot_lights_are_read_and_a_sun_is_skipped() {
        let dir = tempfile::tempdir().unwrap();
        let json = r#"{"asset":{"version":"2.0"},
            "extensionsUsed":["KHR_lights_punctual"],
            "extensionsRequired":["KHR_lights_punctual"],
            "extensions":{"KHR_lights_punctual":{"lights":[
                {"type":"point","color":[1,0.5,0],"intensity":20,"range":8},
                {"type":"spot","intensity":5,"spot":{"innerConeAngle":0.2,"outerConeAngle":0.6}},
                {"type":"directional","intensity":3}]}},
            "nodes":[
                {"translation":[1,2,3],"extensions":{"KHR_lights_punctual":{"light":0}}},
                {"extensions":{"KHR_lights_punctual":{"light":1}}},
                {"extensions":{"KHR_lights_punctual":{"light":2}}}]}"#;
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        let model = load(&path).unwrap();
        assert_eq!(model.lights.len(), 2);
        let point = &model.lights[0];
        assert_eq!(point.kind, LightKind::Point);
        assert_eq!(point.color, [1.0, 0.5, 0.0]);
        assert_eq!((point.intensity, point.range), (20.0, Some(8.0)));
        assert_eq!(point.world.w_axis.truncate().to_array(), [1.0, 2.0, 3.0]);
        let spot = &model.lights[1];
        assert_eq!(spot.kind, LightKind::Spot);
        assert_eq!(spot.color, [1.0, 1.0, 1.0]);
        assert_eq!(spot.range, None);
        assert_eq!((spot.inner_cone_angle, spot.outer_cone_angle), (0.2, 0.6));
    }

    #[test]
    fn typed_empty_nodes_become_points() {
        let dir = tempfile::tempdir().unwrap();
        let nodes = r#"{"name":"start","translation":[1,2,3],"extras":{"type":"spawn"}},
            {"name":"door","extras":{"type":"trigger"}},
            {"name":"note","extras":{"type":"comment"}},
            {"name":"plain"}"#;
        let json = world_data_json(&data_uri(&floats(&TRIANGLE)), nodes);
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        let model = load(&path).unwrap();
        assert_eq!(model.points.len(), 2);
        assert_eq!(model.points[0].kind, PointKind::Spawn);
        assert_eq!(model.points[0].name, "start");
        assert_eq!(
            model.points[0].world.w_axis.truncate().to_array(),
            [1.0, 2.0, 3.0]
        );
        assert_eq!(model.points[1].kind, PointKind::Trigger);
    }

    /// A triangle with a normal and a tangent on each corner, on a node that
    /// has `node` as extra properties.
    fn mirrored_json(node: &str) -> String {
        let mut bytes = floats(&TRIANGLE);
        bytes.extend(floats(&[0.0, 0.0, 1.0].repeat(3)));
        bytes.extend(floats(&[1.0, 0.0, 0.0, 1.0].repeat(3)));
        format!(
            r#"{{"asset":{{"version":"2.0"}},
            "buffers":[{{"byteLength":120,"uri":"{}"}}],
            "bufferViews":[{{"buffer":0,"byteLength":120}}],
            "accessors":[
              {{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}},
              {{"bufferView":0,"byteOffset":36,"componentType":5126,"count":3,"type":"VEC3"}},
              {{"bufferView":0,"byteOffset":72,"componentType":5126,"count":3,"type":"VEC4"}}],
            "meshes":[{{"primitives":[{{"attributes":{{"POSITION":0,"NORMAL":1,"TANGENT":2}}}}]}}],
            "nodes":[{{"mesh":0{node}}}]}}"#,
            data_uri(&bytes)
        )
    }

    #[test]
    fn a_mirrored_node_flips_the_winding_and_the_tangent_sign() {
        let dir = tempfile::tempdir().unwrap();
        let json = mirrored_json(r#","scale":[-1,1,1]"#);
        let model = load(&write(dir.path(), "a.gltf", json.as_bytes())).unwrap();
        let mesh = &model.meshes[0];
        assert_eq!(mesh.indices, [0, 2, 1]);
        assert_eq!(mesh.vertices[1].position, [-1.0, 0.0, 0.0]);
        assert_eq!(mesh.vertices[0].tangent, [-1.0, 0.0, 0.0, -1.0]);
    }

    /// One triangle and two instance translations, (10,0,0) and (0,20,0).
    fn instancing_json(nodes: &str) -> String {
        let mut bytes = floats(&TRIANGLE);
        bytes.extend(floats(&[10.0, 0.0, 0.0, 0.0, 20.0, 0.0]));
        format!(
            r#"{{"asset":{{"version":"2.0"}},
            "extensionsUsed":["EXT_mesh_gpu_instancing"],
            "extensionsRequired":["EXT_mesh_gpu_instancing"],
            "buffers":[{{"byteLength":60,"uri":"{}"}}],
            "bufferViews":[{{"buffer":0,"byteLength":60}}],
            "accessors":[
              {{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}},
              {{"bufferView":0,"byteOffset":36,"componentType":5126,"count":2,"type":"VEC3"}}],
            "meshes":[{{"primitives":[{{"attributes":{{"POSITION":0}}}}]}}],
            "nodes":[{nodes}]}}"#,
            data_uri(&bytes)
        )
    }

    fn load_json(json: &str) -> Model {
        let dir = tempfile::tempdir().unwrap();
        load(&write(dir.path(), "a.gltf", json.as_bytes())).unwrap()
    }

    /// A triangle with one target that lifts every vertex by 2, on `nodes`.
    fn morph_json(mesh_extra: &str, nodes: &str) -> String {
        let mut bin = floats(&TRIANGLE);
        bin.extend(floats(&[0.0, 2.0, 0.0, 0.0, 2.0, 0.0, 0.0, 2.0, 0.0]));
        format!(
            r#"{{"asset":{{"version":"2.0"}},
            "buffers":[{{"byteLength":72,"uri":"{uri}"}}],
            "bufferViews":[{{"buffer":0,"byteLength":36}},{{"buffer":0,"byteOffset":36,"byteLength":36}}],
            "accessors":[
              {{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}},
              {{"bufferView":1,"componentType":5126,"count":3,"type":"VEC3","min":[0,2,0],"max":[0,2,0]}}],
            "meshes":[{{"primitives":[{{"attributes":{{"POSITION":0}},"targets":[{{"POSITION":1}}]}}]{mesh_extra}}}],
            "nodes":[{nodes}],
            "scenes":[{{"nodes":[0]}}],"scene":0}}"#,
            uri = data_uri(&bin),
        )
    }

    #[test]
    fn the_weights_of_a_mesh_move_its_vertices_before_the_node_places_them() {
        let model = load_json(&morph_json(
            r#","weights":[0.5]"#,
            r#"{"mesh":0,"translation":[7,0,0],"scale":[2,2,2]}"#,
        ));

        let [mesh] = &model.meshes[..] else {
            panic!("one mesh")
        };
        // Lifted by 0.5 * 2, then scaled by 2 and moved by 7.
        assert_eq!(mesh.vertices[0].position, [7.0, 2.0, 0.0]);
        assert_eq!(mesh.vertices[1].position, [9.0, 2.0, 0.0]);
    }

    /// A quad, indexed, with a target that lifts vertex `i` by `i`, and a
    /// channel that plays the weight from 0 to 1 over a second. With
    /// `normals` it has a normal for each vertex.
    fn morph_animation_json(normals: bool) -> String {
        let quad = [
            0.0f32, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 1.0, 1.0, 0.0,
        ];
        let mut bin = floats(&quad);
        bin.extend(floats(&[
            0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 2.0, 0.0, 0.0, 3.0, 0.0,
        ]));
        bin.extend(floats(&[0.0, 1.0, 0.0, 1.0]));
        for index in [0u16, 1, 2, 2, 1, 3] {
            bin.extend(index.to_le_bytes());
        }
        let normal_attribute = if normals {
            bin.extend(floats(&[0.0, 0.0, 1.0].repeat(4)));
            r#","NORMAL":4"#
        } else {
            ""
        };
        let normal_accessor = if normals {
            r#",{"bufferView":4,"componentType":5126,"count":4,"type":"VEC3"}"#
        } else {
            ""
        };
        let normal_view = if normals {
            format!(
                r#",{{"buffer":0,"byteOffset":{},"byteLength":48}}"#,
                bin.len() - 48
            )
        } else {
            String::new()
        };
        format!(
            r#"{{"asset":{{"version":"2.0"}},
            "buffers":[{{"byteLength":{length},"uri":"{uri}"}}],
            "bufferViews":[{{"buffer":0,"byteLength":48}},
              {{"buffer":0,"byteOffset":48,"byteLength":48}},
              {{"buffer":0,"byteOffset":96,"byteLength":16}},
              {{"buffer":0,"byteOffset":112,"byteLength":12}}{normal_view}],
            "accessors":[
              {{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}},
              {{"bufferView":1,"componentType":5126,"count":4,"type":"VEC3"}},
              {{"bufferView":2,"componentType":5126,"count":2,"type":"SCALAR","min":[0],"max":[1]}},
              {{"bufferView":3,"componentType":5123,"count":6,"type":"SCALAR"}}{normal_accessor}],
            "meshes":[{{"primitives":[{{"attributes":{{"POSITION":0{normal_attribute}}},"indices":3,
              "targets":[{{"POSITION":1}}]}}],"weights":[0.25]}}],
            "nodes":[{{"mesh":0,"translation":[1,0,0]}}],
            "animations":[{{"name":"lift","channels":[{{"sampler":0,"target":{{"node":0,"path":"weights"}}}}],
              "samplers":[{{"input":2,"output":2,"interpolation":"LINEAR"}}]}}],
            "scenes":[{{"nodes":[0]}}],"scene":0}}"#,
            length = bin.len(),
            uri = data_uri(&bin),
        )
    }

    #[test]
    fn a_weights_channel_keeps_the_offsets_on_the_vertices() {
        let model = load_json(&morph_animation_json(true));

        let [mesh] = &model.meshes[..] else {
            panic!("one mesh")
        };
        assert_eq!(mesh.morph_node, Some(0));
        assert_eq!(mesh.morph_weights, [0.25]);
        // The node is driven, so the mesh is in node space and unlifted.
        assert_eq!(mesh.driver, Some(0));
        assert_eq!(mesh.vertices[0].position, [0.0, 0.0, 0.0]);
        let lifts: Vec<f32> = mesh
            .vertices
            .iter()
            .map(|v| v.morph[0].position[1])
            .collect();
        assert_eq!(lifts, [0.0, 1.0, 2.0, 3.0]);
        let channel = &model.animations[0].channels[0];
        assert_eq!(channel.path, ChannelPath::Weights);
        assert_eq!(channel.width, 1);
    }

    #[test]
    fn morph_offsets_follow_the_vertices_through_flat_normals() {
        let model = load_json(&morph_animation_json(false));

        let mesh = &model.meshes[0];
        // Six corners now, each with the lift of the vertex it came from.
        assert_eq!(mesh.vertices.len(), 6);
        for vertex in &mesh.vertices {
            let lift = match vertex.position {
                [0.0, 0.0, 0.0] => 0.0,
                [1.0, 0.0, 0.0] => 1.0,
                [0.0, 1.0, 0.0] => 2.0,
                _ => 3.0,
            };
            assert_eq!(vertex.morph[0].position[1], lift);
        }
    }

    #[test]
    fn the_weights_of_a_node_replace_those_of_its_mesh() {
        let model = load_json(&morph_json(
            r#","weights":[1.0]"#,
            r#"{"mesh":0,"weights":[0.25]}"#,
        ));

        assert_eq!(model.meshes[0].vertices[0].position, [0.0, 0.5, 0.0]);
    }

    #[test]
    fn nodes_with_different_weights_do_not_share_a_mesh() {
        let model = load_json(&morph_json(
            "",
            r#"{"mesh":0,"weights":[0.0]},{"mesh":0,"weights":[1.0],"translation":[5,0,0]}"#,
        ));

        let mut lifted: Vec<f32> = model
            .meshes
            .iter()
            .map(|mesh| mesh.vertices[0].position[1])
            .collect();
        lifted.sort_by(f32::total_cmp);
        assert_eq!(lifted, [0.0, 2.0]);
    }

    #[test]
    fn nodes_that_share_a_mesh_store_it_once() {
        let model = load_json(&instancing_json(
            r#"{"mesh":0,"translation":[1,0,0]},{"mesh":0,"translation":[0,5,0]}"#,
        ));
        assert_eq!(model.meshes.len(), 1);
        let mesh = &model.meshes[0];
        assert_eq!(mesh.vertices[1].position, [1.0, 0.0, 0.0]);
        let places: Vec<_> = mesh.instances.iter().map(|m| m.w_axis.truncate()).collect();
        assert_eq!(places, [Vec3::new(1.0, 0.0, 0.0), Vec3::new(0.0, 5.0, 0.0)]);
    }

    #[test]
    fn a_node_with_one_mesh_use_stays_baked() {
        let model = load_json(&instancing_json(r#"{"mesh":0,"translation":[1,0,0]}"#));
        assert!(model.meshes[0].instances.is_empty());
        assert_eq!(model.meshes[0].vertices[0].position, [1.0, 0.0, 0.0]);
    }

    #[test]
    fn gpu_instancing_makes_one_matrix_per_instance() {
        let model = load_json(&instancing_json(
            r#"{"mesh":0,"translation":[0,0,1],
                "extensions":{"EXT_mesh_gpu_instancing":{"attributes":{"TRANSLATION":1}}}}"#,
        ));
        assert_eq!(model.meshes.len(), 1);
        let mesh = &model.meshes[0];
        assert_eq!(mesh.vertices[1].position, [1.0, 0.0, 0.0]);
        let places: Vec<_> = mesh.instances.iter().map(|m| m.w_axis.truncate()).collect();
        assert_eq!(
            places,
            [Vec3::new(10.0, 0.0, 1.0), Vec3::new(0.0, 20.0, 1.0)]
        );
    }

    #[test]
    fn mirrored_instances_get_their_own_flipped_copy() {
        let model = load_json(&instancing_json(
            r#"{"mesh":0},{"mesh":0,"scale":[-1,1,1],"translation":[4,0,0]}"#,
        ));
        assert_eq!(model.meshes.len(), 2);
        let (upright, mirrored) = (&model.meshes[0], &model.meshes[1]);
        // With no normals the corners are unwelded in drawing order, so the
        // swapped winding shows as the second and third corners trading.
        assert_eq!(upright.vertices[1].position, [1.0, 0.0, 0.0]);
        assert_eq!(mirrored.vertices[1].position[1], 1.0);
        // The instance matrix puts the flipped vertices back where the node
        // places them.
        let at = mirrored.instances[0].transform_point3(Vec3::from(mirrored.vertices[1].position));
        assert_eq!(at, Vec3::new(4.0, 1.0, 0.0));
        assert!(mirrored.instances[0].determinant() > 0.0);
    }

    #[test]
    fn a_node_that_does_not_mirror_keeps_the_winding() {
        let dir = tempfile::tempdir().unwrap();
        let json = mirrored_json(r#","scale":[-1,-1,1]"#);
        let model = load(&write(dir.path(), "a.gltf", json.as_bytes())).unwrap();
        assert_eq!(model.meshes[0].indices, [0, 1, 2]);
        assert_eq!(model.meshes[0].vertices[0].tangent[3], 1.0);
    }

    #[test]
    fn a_required_material_extension_must_be_supported() {
        let required = |name: &str| {
            let json =
                format!(r#"{{"asset":{{"version":"2.0"}},"extensionsRequired":["{name}"]}}"#);
            parse(json.as_bytes()).is_ok()
        };
        assert!(required("KHR_materials_clearcoat"));
        assert!(required("KHR_materials_diffuse_transmission"));
        assert!(required("KHR_materials_emissive_strength"));
        assert!(!required("KHR_materials_transmission"));
        assert!(required("KHR_materials_unlit"));
    }

    #[test]
    fn dropped_material_features_are_listed() {
        let json = r#"{"asset":{"version":"2.0"},
            "images":[{"uri":"a.png"}],
            "textures":[{"source":0},{"source":0}],
            "materials":[
              {"alphaMode":"OPAQUE",
               "pbrMetallicRoughness":{"baseColorTexture":{"index":1,"texCoord":1}},
               "emissiveTexture":{"index":0}},
              {"alphaMode":"MASK"}]}"#;
        let gltf = parse(json.as_bytes()).unwrap();
        let materials: Vec<_> = gltf.materials().collect();
        assert_eq!(
            dropped_material_features(&materials[0]),
            ["texCoord 1 is read as texCoord 0"]
        );
        assert!(dropped_material_features(&materials[1]).is_empty());
    }

    #[test]
    fn emissive_normal_and_occlusion_factors_are_read() {
        let dir = tempfile::tempdir().unwrap();
        let json = format!(
            r#"{{"asset":{{"version":"2.0"}},
            "buffers":[{{"byteLength":36,"uri":"{}"}}],
            "bufferViews":[{{"buffer":0,"byteLength":36}}],
            "accessors":[{{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3",
                "min":[0,0,0],"max":[1,1,0]}}],
            "images":[{{"uri":"tex.png"}}],
            "textures":[{{"source":0}}],
            "materials":[
              {{"emissiveFactor":[0.5,0.25,0],
               "normalTexture":{{"index":0,"scale":0.5}},
               "occlusionTexture":{{"index":0,"strength":0.25}},
               "extensions":{{"KHR_materials_emissive_strength":{{"emissiveStrength":4}}}}}},
              {{"emissiveFactor":[1,1,1]}},
              {{"normalTexture":{{"index":0}},"occlusionTexture":{{"index":0}}}}],
            "meshes":[{{"primitives":[
              {{"attributes":{{"POSITION":0}},"material":0}},
              {{"attributes":{{"POSITION":0}},"material":1}},
              {{"attributes":{{"POSITION":0}},"material":2}},
              {{"attributes":{{"POSITION":0}}}}]}}],
            "nodes":[{{"mesh":0}}]}}"#,
            data_uri(&floats(&TRIANGLE))
        );
        write(
            dir.path(),
            "tex.png",
            &png_bytes(1, 1, &[255, 255, 255, 255]),
        );
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        let model = load(&path).unwrap();
        let [strong, plain, untouched, none] = &model.meshes[..] else {
            panic!("four meshes")
        };
        // The strength multiplies the factor.
        assert_eq!(strong.emissive_factor, [2.0, 1.0, 0.0]);
        assert_eq!(strong.normal_scale, 0.5);
        assert_eq!(strong.occlusion_strength, 0.25);
        assert_eq!(plain.emissive_factor, [1.0; 3]);
        // The glTF defaults.
        assert_eq!(untouched.emissive_factor, [0.0; 3]);
        assert_eq!(
            (untouched.normal_scale, untouched.occlusion_strength),
            (1.0, 1.0)
        );
        assert_eq!(none.emissive_factor, [0.0; 3]);
        assert_eq!((none.normal_scale, none.occlusion_strength), (1.0, 1.0));
    }

    #[test]
    fn vertex_colors_are_read_as_rgba() {
        let dir = tempfile::tempdir().unwrap();
        // Positions, then three vec4 unsigned byte colors, normalized.
        let mut buffer = floats(&TRIANGLE);
        buffer.extend([255, 0, 0, 255, 0, 255, 0, 128, 0, 0, 255, 0]);
        let json = format!(
            r#"{{"asset":{{"version":"2.0"}},
            "buffers":[{{"byteLength":48,"uri":"{}"}}],
            "bufferViews":[{{"buffer":0,"byteLength":36}},
                           {{"buffer":0,"byteOffset":36,"byteLength":12}}],
            "accessors":[
              {{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3",
                "min":[0,0,0],"max":[1,1,0]}},
              {{"bufferView":1,"componentType":5121,"normalized":true,"count":3,"type":"VEC4"}}],
            "meshes":[{{"primitives":[
              {{"attributes":{{"POSITION":0,"COLOR_0":1}}}},
              {{"attributes":{{"POSITION":0}}}}]}}],
            "nodes":[{{"mesh":0}}]}}"#,
            data_uri(&buffer)
        );
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        let model = load(&path).unwrap();
        let [colored, plain] = &model.meshes[..] else {
            panic!("two meshes")
        };
        let colors: Vec<_> = colored.vertices.iter().map(|v| v.color).collect();
        assert_eq!(
            colors,
            [
                [1.0, 0.0, 0.0, 1.0],
                [0.0, 1.0, 0.0, 128.0 / 255.0],
                [0.0, 0.0, 1.0, 0.0]
            ]
        );
        // No COLOR_0 leaves the albedo as it is.
        assert!(plain.vertices.iter().all(|v| v.color == [1.0; 4]));
    }

    #[test]
    fn a_blend_material_is_blended() {
        let dir = tempfile::tempdir().unwrap();
        let json = format!(
            r#"{{"asset":{{"version":"2.0"}},
            "buffers":[{{"byteLength":36,"uri":"{}"}}],
            "bufferViews":[{{"buffer":0,"byteLength":36}}],
            "accessors":[{{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3",
                "min":[0,0,0],"max":[1,1,0]}}],
            "materials":[{{"alphaMode":"BLEND","alphaCutoff":0.25}},{{"alphaMode":"MASK"}},{{}}],
            "meshes":[{{"primitives":[
              {{"attributes":{{"POSITION":0}},"material":0}},
              {{"attributes":{{"POSITION":0}},"material":1}},
              {{"attributes":{{"POSITION":0}},"material":2}}]}}],
            "nodes":[{{"mesh":0}}]}}"#,
            data_uri(&floats(&TRIANGLE))
        );
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        let model = load(&path).unwrap();
        let [blend, mask, opaque] = &model.meshes[..] else {
            panic!("three meshes")
        };
        assert_eq!(blend.alpha_mode, AlphaMode::Blend);
        // The cutoff only means something for MASK.
        assert_eq!(blend.alpha_cutoff, 0.0);
        assert_eq!(mask.alpha_mode, AlphaMode::Mask);
        assert_eq!(opaque.alpha_mode, AlphaMode::Opaque);
    }

    #[test]
    fn an_unlit_material_is_marked_unlit() {
        let dir = tempfile::tempdir().unwrap();
        let json = format!(
            r#"{{"asset":{{"version":"2.0"}},
            "extensionsRequired":["KHR_materials_unlit"],
            "buffers":[{{"byteLength":36,"uri":"{}"}}],
            "bufferViews":[{{"buffer":0,"byteLength":36}}],
            "accessors":[{{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3",
                "min":[0,0,0],"max":[1,1,0]}}],
            "materials":[
              {{"extensions":{{"KHR_materials_unlit":{{}}}}}},
              {{}}],
            "meshes":[{{"primitives":[
              {{"attributes":{{"POSITION":0}},"material":0}},
              {{"attributes":{{"POSITION":0}},"material":1}}]}}],
            "nodes":[{{"mesh":0}}]}}"#,
            data_uri(&floats(&TRIANGLE))
        );
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        let model = load(&path).unwrap();
        let [unlit, lit] = &model.meshes[..] else {
            panic!("two meshes")
        };
        assert_eq!(unlit.shading, Shading::Unlit);
        assert_eq!(lit.shading, Shading::Lit);
    }

    #[test]
    fn percent_escapes() {
        assert_eq!(percent_decode("a%20b%2Fc%zz%"), "a b/c%zz%");
    }

    /// A glTF with one triangle, the times 0 and 1, and `output` as the sampler
    /// output of a single channel.
    fn animated_json(
        nodes: &str,
        target: &str,
        interpolation: &str,
        output_type: &str,
        output: &[f32],
    ) -> String {
        let mut bin = floats(&TRIANGLE);
        bin.extend(floats(&[0.0, 1.0]));
        bin.extend(floats(output));
        let per_key = match output_type {
            "VEC4" => 4,
            _ => 3,
        };
        format!(
            r#"{{"asset":{{"version":"2.0"}},
            "buffers":[{{"byteLength":{length},"uri":"{uri}"}}],
            "bufferViews":[{{"buffer":0,"byteLength":36}},
              {{"buffer":0,"byteOffset":36,"byteLength":8}},
              {{"buffer":0,"byteOffset":44,"byteLength":{output_bytes}}}],
            "accessors":[
              {{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}},
              {{"bufferView":1,"componentType":5126,"count":2,"type":"SCALAR","min":[0],"max":[1]}},
              {{"bufferView":2,"componentType":5126,"count":{count},"type":"{output_type}"}}],
            "meshes":[{{"primitives":[{{"attributes":{{"POSITION":0}}}}]}}],
            "nodes":{nodes},
            "animations":[{{"name":"clip",
              "samplers":[{{"input":1,"output":2,"interpolation":"{interpolation}"}}],
              "channels":[{{"sampler":0,"target":{target}}}]}}]}}"#,
            length = bin.len(),
            uri = data_uri(&bin),
            output_bytes = output.len() * 4,
            count = output.len() / per_key,
        )
    }

    #[test]
    fn an_animated_node_keeps_its_mesh_in_node_space() {
        let json = animated_json(
            r#"[{"mesh":0,"translation":[1,2,3]}]"#,
            r#"{"node":0,"path":"translation"}"#,
            "LINEAR",
            "VEC3",
            &[1.0, 2.0, 3.0, 1.0, 5.0, 3.0],
        );
        let model = load_json(&json);

        let [mesh] = &model.meshes[..] else {
            panic!("one mesh")
        };
        assert_eq!(mesh.driver, Some(0));
        assert_eq!(
            mesh.instances,
            [Mat4::from_translation(Vec3::new(1.0, 2.0, 3.0))]
        );
        assert_eq!(mesh.vertices[1].position, [1.0, 0.0, 0.0]);

        let [node] = &model.nodes[..] else {
            panic!("one node")
        };
        assert_eq!(node.parent, None);
        assert_eq!(node.translation, [1.0, 2.0, 3.0]);
        assert_eq!(node.scale, [1.0; 3]);

        let [clip] = &model.animations[..] else {
            panic!("one clip")
        };
        assert_eq!(clip.name, "clip");
        assert_eq!(clip.duration, 1.0);
        let [channel] = &clip.channels[..] else {
            panic!("one channel")
        };
        assert_eq!(channel.path, ChannelPath::Translation);
        assert_eq!(channel.interpolation, Interpolation::Linear);
        assert_eq!(channel.times, [0.0, 1.0]);
        assert_eq!(channel.values, [1.0, 2.0, 3.0, 1.0, 5.0, 3.0]);
    }

    #[test]
    fn a_child_of_an_animated_node_is_driven_by_itself() {
        let json = animated_json(
            r#"[{"children":[1]},{"mesh":0,"translation":[0,1,0]}]"#,
            r#"{"node":0,"path":"scale"}"#,
            "STEP",
            "VEC3",
            &[1.0, 1.0, 1.0, 2.0, 2.0, 2.0],
        );
        let model = load_json(&json);

        let [mesh] = &model.meshes[..] else {
            panic!("one mesh")
        };
        assert_eq!(mesh.driver, Some(1));
        assert_eq!(mesh.instances, [Mat4::from_translation(Vec3::Y)]);
        assert_eq!(model.nodes.len(), 2);
        assert_eq!(model.nodes[1].parent, Some(0));
        assert_eq!(
            model.animations[0].channels[0].interpolation,
            Interpolation::Step
        );
    }

    #[test]
    fn a_node_no_clip_moves_stays_baked() {
        let json = animated_json(
            r#"[{"mesh":0,"translation":[1,2,3]},{}]"#,
            r#"{"node":1,"path":"translation"}"#,
            "LINEAR",
            "VEC3",
            &[0.0; 6],
        );
        let model = load_json(&json);

        let [mesh] = &model.meshes[..] else {
            panic!("one mesh")
        };
        assert_eq!(mesh.driver, None);
        assert!(mesh.instances.is_empty());
        assert_eq!(mesh.vertices[1].position, [2.0, 2.0, 3.0]);
    }

    #[test]
    fn a_rotation_and_a_cubic_spline_read_their_widths() {
        let rotation = animated_json(
            r#"[{"mesh":0}]"#,
            r#"{"node":0,"path":"rotation"}"#,
            "LINEAR",
            "VEC4",
            &[0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 1.0, 0.0],
        );
        let model = load_json(&rotation);
        assert_eq!(model.animations[0].channels[0].path, ChannelPath::Rotation);
        assert_eq!(model.animations[0].channels[0].values.len(), 8);

        // Three values a key: in tangent, value, out tangent.
        let cubic = animated_json(
            r#"[{"mesh":0}]"#,
            r#"{"node":0,"path":"translation"}"#,
            "CUBICSPLINE",
            "VEC3",
            &[0.0; 18],
        );
        let model = load_json(&cubic);
        assert_eq!(
            model.animations[0].channels[0].interpolation,
            Interpolation::CubicSpline
        );
        assert_eq!(model.animations[0].channels[0].values.len(), 18);
    }

    #[test]
    fn a_channel_with_the_wrong_number_of_values_is_an_error() {
        // Two times, three values.
        let json = animated_json(
            r#"[{"mesh":0}]"#,
            r#"{"node":0,"path":"translation"}"#,
            "LINEAR",
            "VEC3",
            &[0.0; 9],
        );
        let dir = tempfile::tempdir().unwrap();
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        assert!(load(&path).is_err());
    }

    #[test]
    fn a_file_with_no_animation_has_no_nodes() {
        let dir = tempfile::tempdir().unwrap();
        let json = gltf_json(&data_uri(&floats(&TRIANGLE)), "");
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        let model = load(&path).unwrap();
        assert!(model.nodes.is_empty());
        assert!(model.animations.is_empty());
        assert_eq!(model.meshes[0].driver, None);
    }

    /// A skinned triangle: a mesh node at x = 7 with a skin of two joints, the
    /// second a child of the first, whose inverse bind matrix moves by -1 in y.
    fn skinned_json(joints: [u8; 12], weights: [f32; 12]) -> String {
        skinned_indexed_json(joints, weights, &[])
    }

    /// The same with `indices` as an index buffer, or none when empty.
    fn skinned_indexed_json(joints: [u8; 12], weights: [f32; 12], indices: &[u16]) -> String {
        let mut bin = floats(&TRIANGLE);
        bin.extend(joints);
        bin.extend(floats(&weights));
        let mut identity = glam::Mat4::IDENTITY.to_cols_array();
        bin.extend(floats(&identity));
        identity[13] = -1.0;
        bin.extend(floats(&identity));
        for index in indices {
            bin.extend(index.to_le_bytes());
        }
        let (index_view, index_accessor, index_attribute) = if indices.is_empty() {
            (String::new(), String::new(), String::new())
        } else {
            (
                format!(
                    r#",{{"buffer":0,"byteOffset":224,"byteLength":{}}}"#,
                    indices.len() * 2
                ),
                format!(
                    r#",{{"bufferView":4,"componentType":5123,"count":{},"type":"SCALAR"}}"#,
                    indices.len()
                ),
                r#","indices":4"#.to_string(),
            )
        };
        format!(
            r#"{{"asset":{{"version":"2.0"}},
            "buffers":[{{"byteLength":{length},"uri":"{uri}"}}],
            "bufferViews":[{{"buffer":0,"byteLength":36}},
              {{"buffer":0,"byteOffset":36,"byteLength":12}},
              {{"buffer":0,"byteOffset":48,"byteLength":48}},
              {{"buffer":0,"byteOffset":96,"byteLength":128}}{index_view}],
            "accessors":[
              {{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}},
              {{"bufferView":1,"componentType":5121,"count":3,"type":"VEC4"}},
              {{"bufferView":2,"componentType":5126,"count":3,"type":"VEC4"}},
              {{"bufferView":3,"componentType":5126,"count":2,"type":"MAT4"}}{index_accessor}],
            "meshes":[{{"primitives":[{{"attributes":{{"POSITION":0,"JOINTS_0":1,"WEIGHTS_0":2}}{index_attribute}}}]}}],
            "nodes":[{{"mesh":0,"skin":0,"translation":[7,0,0]}},{{"children":[2]}},{{"translation":[0,1,0]}}],
            "skins":[{{"joints":[1,2],"inverseBindMatrices":3}}]}}"#,
            length = bin.len(),
            uri = data_uri(&bin),
        )
    }

    #[test]
    fn a_skinned_mesh_keeps_the_space_of_its_joints() {
        let model = load_json(&skinned_json(
            [0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0],
            [0.75, 0.25, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.5, 0.5, 0.0, 0.0],
        ));

        let [mesh] = &model.meshes[..] else {
            panic!("one mesh")
        };
        assert!(mesh.skinned);
        assert!(mesh.instances.is_empty());
        assert_eq!(mesh.driver, None);
        // The mesh node is at x = 7, and the joints ignore it.
        assert_eq!(mesh.vertices[1].position, [1.0, 0.0, 0.0]);
        assert_eq!(mesh.vertices[0].joints, [0, 1, 0, 0]);
        assert_eq!(mesh.vertices[0].weights, [0.75, 0.25, 0.0, 0.0]);

        let nodes: Vec<u32> = model.joints.iter().map(|joint| joint.node).collect();
        assert_eq!(nodes, [1, 2]);
        assert_eq!(model.joints[1].inverse_bind[13], -1.0);
        // The joints need the node table, with no clip in the file.
        assert_eq!(model.nodes.len(), 3);
        assert!(model.animations.is_empty());
    }

    #[test]
    fn the_weights_of_a_vertex_add_up_to_one() {
        let model = load_json(&skinned_json(
            [0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
            [2.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0],
        ));
        let [mesh] = &model.meshes[..] else {
            panic!("one mesh")
        };
        let [a, b, ..] = mesh.vertices[0].weights;
        assert!((a - 2.0 / 3.0).abs() < 1e-6 && (b - 1.0 / 3.0).abs() < 1e-6);
        // No weight at all: nothing moves the vertex.
        assert_eq!(mesh.vertices[1].weights, [0.0; 4]);
    }

    #[test]
    fn skin_data_follows_the_vertices_through_flat_normals() {
        // No normals, so the vertices are unwelded to one for each corner. The
        // corners of the second triangle have to keep their own weights.
        let json = skinned_indexed_json(
            [0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0],
            [0.75, 0.25, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.5, 0.5, 0.0, 0.0],
            &[0, 1, 2, 2, 1, 0],
        );
        let model = load_json(&json);
        let [mesh] = &model.meshes[..] else {
            panic!("one mesh")
        };
        assert_eq!(mesh.vertices.len(), 6);
        assert_eq!(mesh.vertices[3].weights, [0.5, 0.5, 0.0, 0.0]);
        assert_eq!(mesh.vertices[4].weights, [1.0, 0.0, 0.0, 0.0]);
        assert_eq!(mesh.vertices[5].joints, [0, 1, 0, 0]);
    }

    #[test]
    fn a_joint_past_the_skin_is_an_error() {
        let json = skinned_json(
            [2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
            [1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0],
        );
        let dir = tempfile::tempdir().unwrap();
        let path = write(dir.path(), "a.gltf", json.as_bytes());
        assert!(load(&path).is_err());
    }
}
