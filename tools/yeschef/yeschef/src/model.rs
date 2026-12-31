//! Bakes a glTF or GLB to a `.spnga` model: tangents, vertex order, the
//! cluster LOD hierarchy, packed vertices and BC7 or BC5 textures.
//!
//! The steps, one mesh per task on the pool:
//! 1. Generate tangents when the file has none.
//! 2. Weld, then order vertices and triangles for the cache, the overdraw and
//!    the fetch.
//! 3. Build the cluster hierarchy (`clusterlod`) for opaque meshes. A cutout
//!    surface changes shape through its alpha when simplified, so it keeps
//!    LOD0 only.
//! 4. Pack the normal and tangent into 10:10:10:2 integers.

use crate::bake::write_file;
use crate::import::{
    self, AlphaMode, Light, LightKind, Mesh, Model, NamedPoint, PointKind, Vertex,
};
use crate::manifest::CollisionSource;
use crate::texture::{self, TextureKind};
use anyhow::{Context, Result, bail};
use meshopt::{
    ClodBounds, ClodMesh, SimplifyVertex, TangentOptions, VertexDataAdapter, clod_build,
    clod_default_config, generate_position_remap, generate_tangents, generate_vertex_remap,
    optimize_overdraw_in_place, optimize_vertex_cache_in_place, optimize_vertex_fetch_in_place,
    remap_index_buffer, remap_vertex_buffer, typed_to_bytes,
};
use rayon::prelude::*;
use std::collections::HashMap;
use std::path::Path;
use yeschef_format::model::{
    self as container, Animation as FileAnimation, Channel as FileChannel, Mesh as FileMesh, World,
};
use yeschef_format::{
    ANIMATION_NAME_BYTES, ChannelEntry, ClusterBounds, JointEntry, LIGHT_POINT, LIGHT_SPOT,
    LightEntry, MAX_MORPH_TARGETS, MeshCluster, MeshEntry, MorphDelta, NO_DRIVER, NodeEntry,
    POINT_NAME_BYTES, POINT_SPAWN, POINT_TRIGGER, PackedVertex, PointEntry, SkinVertex,
};

/// Triangles per cluster, the `clusterlod` default for rasterization.
const CLUSTER_TRIANGLES: usize = 128;

/// The normals steer the simplifier, with the weight the meshoptimizer docs
/// suggest for unit normals.
const NORMAL_WEIGHTS: [f32; 3] = [0.5; 3];

/// `clusterlod` simplifies in permissive mode, which may collapse across a
/// seam unless the attribute that splits it is protected. Protect all five
/// floats (normal and UV), so UV seams and hard normal edges stay where they
/// are.
const PROTECTED_ATTRIBUTES: u32 = 0b11111;

/// A mesh with vertex colors also steers the simplifier by the color, so a
/// simplified cluster keeps its gradients, and protects its seams. The UVs
/// have no weight; they are here so the protection reaches them.
const COLOR_WEIGHTS: [f32; 8] = [0.5, 0.5, 0.5, 0.0, 0.0, 0.5, 0.5, 0.5];
const COLOR_PROTECTED_ATTRIBUTES: u32 = 0b1111_1111;

/// Overdraw may cost this much vertex cache efficiency.
const OVERDRAW_THRESHOLD: f32 = 1.05;

/// A mesh ready to write.
struct Baked {
    vertices: Vec<PackedVertex>,
    indices: Vec<u32>,
    /// Empty when the mesh is one LOD0 range.
    clusters: Vec<MeshCluster>,
    /// One per vertex for a skinned mesh, else empty.
    skin: Vec<SkinVertex>,
    /// The offsets of every morph target of each vertex in turn, or empty
    /// when no channel gives the mesh weights.
    morph: Vec<MorphDelta>,
}

/// Replaces the vertices by one per triangle corner, each with its tangent.
fn generate_corner_tangents(vertices: &mut Vec<Vertex>, indices: &mut Vec<u32>) {
    if indices.is_empty() || vertices.is_empty() {
        return;
    }
    let positions: Vec<[f32; 3]> = vertices.iter().map(|v| v.position).collect();
    let normals: Vec<[f32; 3]> = vertices.iter().map(|v| v.normal).collect();
    let uvs: Vec<[f32; 2]> = vertices.iter().map(|v| v.tex_coords).collect();
    let tangents = generate_tangents(
        Some(indices),
        &positions,
        &normals,
        &uvs,
        TangentOptions::Compatible,
    );
    *vertices = indices
        .iter()
        .zip(&tangents)
        .map(|(&index, &tangent)| Vertex {
            tangent,
            ..vertices[index as usize]
        })
        .collect();
    *indices = (0..vertices.len() as u32).collect();
}

/// Welds equal vertices and orders vertices and triangles for the GPU.
fn optimize(vertices: &mut Vec<Vertex>, indices: &mut Vec<u32>) {
    if indices.is_empty() || vertices.is_empty() {
        return;
    }
    let (count, remap) = generate_vertex_remap(vertices, Some(indices));
    *indices = remap_index_buffer(Some(indices), vertices.len(), &remap);
    *vertices = remap_vertex_buffer(vertices, count, &remap);

    optimize_vertex_cache_in_place(indices, count);
    let adapter = VertexDataAdapter::new(typed_to_bytes(vertices), size_of::<Vertex>(), 0)
        .expect("a vertex is a whole number of floats");
    optimize_overdraw_in_place(indices, &adapter, OVERDRAW_THRESHOLD);
    fetch_order(vertices, indices);
}

/// Orders the vertices by first use. The count it keeps can be lower than the
/// remapped count, and the tail is unused and must not ship.
fn fetch_order(vertices: &mut Vec<Vertex>, indices: &mut [u32]) {
    let used = optimize_vertex_fetch_in_place(indices, vertices);
    vertices.truncate(used);
}

fn to_bounds(bounds: ClodBounds) -> ClusterBounds {
    ClusterBounds {
        center: bounds.center,
        radius: bounds.radius,
        error: bounds.error,
    }
}

/// Locks every vertex on an open edge, which is an edge that only one triangle
/// uses.
/// Edges are counted by position, so a UV seam is not an open edge.
/// `clusterlod` locks the borders between its own groups, but not the border
/// of the mesh, and Sponza's meshes meet along those borders. A border vertex
/// that moves opens a crack to the next mesh.
fn lock_open_borders(vertices: &[Vertex], indices: &[u32]) -> Vec<SimplifyVertex> {
    let adapter = VertexDataAdapter::new(typed_to_bytes(vertices), size_of::<Vertex>(), 0)
        .expect("a vertex is a whole number of floats");
    let remap = generate_position_remap(&adapter);

    let mut edge_uses: HashMap<u64, u32> = HashMap::new();
    for triangle in indices.as_chunks::<3>().0 {
        for e in 0..3 {
            let a = remap[triangle[e] as usize];
            let b = remap[triangle[(e + 1) % 3] as usize];
            *edge_uses
                .entry(u64::from(a.min(b)) << 32 | u64::from(a.max(b)))
                .or_default() += 1;
        }
    }

    let mut locks = vec![SimplifyVertex::None; vertices.len()];
    for (edge, uses) in edge_uses {
        if uses == 1 {
            locks[(edge >> 32) as usize] = SimplifyVertex::Lock;
            locks[(edge & 0xFFFF_FFFF) as usize] = SimplifyVertex::Lock;
        }
    }
    // `remap` points each vertex at the first vertex with its position, so
    // copy the lock to every other vertex at that position.
    (0..locks.len()).map(|v| locks[remap[v] as usize]).collect()
}

/// The cluster hierarchy over `indices`, which it rewrites in cluster order.
fn build_clusters(vertices: &mut Vec<Vertex>, indices: &mut Vec<u32>) -> Vec<MeshCluster> {
    // normal xyz, then uv, then the color rgb of a mesh that has one
    let colored = vertices.iter().any(|v| v.color != Vertex::default().color);
    let attributes: Vec<f32> = vertices
        .iter()
        .flat_map(|v| {
            let [x, y, z] = v.normal;
            let [r, g, b, _] = v.color;
            let mut attributes = vec![x, y, z, v.tex_coords[0], v.tex_coords[1]];
            if colored {
                attributes.extend([r, g, b]);
            }
            attributes
        })
        .collect();
    let (floats, weights, protected) = if colored {
        (8, &COLOR_WEIGHTS[..], COLOR_PROTECTED_ATTRIBUTES)
    } else {
        (5, &NORMAL_WEIGHTS[..], PROTECTED_ATTRIBUTES)
    };
    let locks = lock_open_borders(vertices, indices);
    let adapter = VertexDataAdapter::new(typed_to_bytes(vertices), size_of::<Vertex>(), 0)
        .expect("a vertex is a whole number of floats");
    let mesh = ClodMesh {
        vertex_attributes: &attributes,
        vertex_attributes_stride: floats * size_of::<f32>(),
        vertex_lock: Some(&locks),
        attribute_weights: weights,
        attribute_protect_mask: protected,
        ..ClodMesh::new(indices, &adapter)
    };

    let mut out_indices: Vec<u32> = Vec::with_capacity(indices.len());
    let mut clusters = Vec::new();
    // `ClodGroup::simplified` of each group, by the id the callback returns.
    let mut groups: Vec<ClodBounds> = Vec::new();
    clod_build(
        clod_default_config(CLUSTER_TRIANGLES),
        &mesh,
        |group, group_clusters| {
            for cluster in group_clusters {
                clusters.push(MeshCluster {
                    first_index: out_indices.len() as u32,
                    index_count: cluster.indices.len() as u32,
                    depth: group.depth as u32,
                    // A simplified cluster has the error of the group it was
                    // made from. LOD0 has none.
                    bounds: if cluster.refined < 0 {
                        ClusterBounds::default()
                    } else {
                        to_bounds(groups[cluster.refined as usize])
                    },
                    parent: to_bounds(group.simplified),
                });
                out_indices.extend_from_slice(cluster.indices);
            }
            groups.push(group.simplified);
            (groups.len() - 1) as i32
        },
    );
    *indices = out_indices;

    // The triangles are in a new order, so the fetch order no longer holds.
    // Only index values change, not their positions, so the cluster ranges
    // stay valid.
    fetch_order(vertices, indices);
    clusters
}

/// `meshopt_quantizeSnorm`: -1..1 to an `n` bit signed integer.
fn quantize_snorm(v: f32, n: u32) -> i32 {
    let scale = ((1 << (n - 1)) - 1) as f32;
    let round = if v >= 0.0 { 0.5 } else { -0.5 };
    (v.clamp(-1.0, 1.0) * scale + round) as i32
}

/// Four unsigned normalized bytes, red in the lowest.
fn pack_unorm8x4(v: [f32; 4]) -> u32 {
    let byte = |f: f32| (f.clamp(0.0, 1.0) * 255.0 + 0.5) as u32;
    byte(v[0]) | byte(v[1]) << 8 | byte(v[2]) << 16 | byte(v[3]) << 24
}

/// Four weights as unsigned normalized bytes that add up to 255, the first in
/// the lowest. The weights are scaled to add up to 1 first. A vertex that no
/// joint moves is 0.
fn pack_weights(weights: [f32; 4]) -> u32 {
    let sum: f32 = weights.iter().sum();
    if sum.is_nan() || sum <= 0.0 {
        return 0;
    }
    let mut bytes = weights.map(|w| (w / sum * 255.0).round() as i32);
    // Rounding can miss 255 by a byte or two. The largest weight absorbs it.
    let largest = (0..4).max_by_key(|&i| bytes[i]).unwrap_or(0);
    bytes[largest] += 255 - bytes.iter().sum::<i32>();
    bytes
        .iter()
        .enumerate()
        .fold(0, |packed, (i, &byte)| packed | (byte as u32) << (8 * i))
}

/// x, y, z in 10 bits each and w in 2, in packed 2_10_10_10 bit order.
fn pack_snorm_1010102(v: [f32; 4]) -> u32 {
    let bits = |f: f32, n: u32| (quantize_snorm(f, n) as u32) & ((1 << n) - 1);
    bits(v[0], 10) | bits(v[1], 10) << 10 | bits(v[2], 10) << 20 | bits(v[3], 2) << 30
}

fn prepare(mesh: &Mesh) -> Baked {
    let mut vertices = mesh.vertices.clone();
    let mut indices = mesh.indices.clone();
    if mesh.needs_tangents {
        generate_corner_tangents(&mut vertices, &mut indices);
    }
    optimize(&mut vertices, &mut indices);

    // A cutout surface changes shape through its texture alpha when
    // simplified, so those meshes keep LOD0 only.
    // A skinned mesh keeps LOD0 only: simplifying it would have to move the
    // joint weights as well, and the cluster bounds are for one pose.
    // A mesh with morph targets does too: the offsets would need the same.
    let clusters = if mesh.alpha_mode == AlphaMode::Opaque
        && !indices.is_empty()
        && !mesh.skinned
        && mesh.morph_node.is_none()
    {
        build_clusters(&mut vertices, &mut indices)
    } else {
        Vec::new()
    };

    let skin = if mesh.skinned {
        vertices
            .iter()
            .map(|v| SkinVertex {
                joints: v.joints,
                weights: pack_weights(v.weights),
            })
            .collect()
    } else {
        Vec::new()
    };
    let targets = mesh.morph_weights.len();
    let morph = if mesh.morph_node.is_some() {
        vertices
            .iter()
            .flat_map(|v| v.morph[..targets].iter().copied())
            .collect()
    } else {
        Vec::new()
    };
    let vertices = vertices
        .iter()
        .map(|v| PackedVertex {
            position: v.position,
            tex_coords: v.tex_coords,
            normal: pack_snorm_1010102([v.normal[0], v.normal[1], v.normal[2], 0.0]),
            tangent: pack_snorm_1010102(v.tangent),
            color: pack_unorm8x4(v.color),
        })
        .collect();
    Baked {
        vertices,
        indices,
        clusters,
        skin,
        morph,
    }
}

/// What each texture slot wants, in the order of the baked file.
const SLOT_KINDS: [TextureKind; 6] = [
    TextureKind::Color,
    TextureKind::Normal,
    TextureKind::Linear,
    TextureKind::Color,
    TextureKind::Linear,
    TextureKind::Linear,
];

struct EncodedTextures {
    files: Vec<Vec<u8>>,
    /// The file index of each slot of each mesh, or -1.
    mesh_slots: Vec<[i32; 6]>,
}

/// A KTX2 file for each image a mesh uses, in the order the meshes first use
/// them, and the file index of each mesh slot. The file does not depend on the
/// order the importer decoded in.
fn encode_textures(model: &Model) -> Result<EncodedTextures> {
    // The file holds one encoding per image, so the first slot that uses an
    // image picks its kind.
    let mut kinds: Vec<Option<TextureKind>> = vec![None; model.images.len()];
    // The alpha a texel of an image needs to pass its MASK material's test:
    // the cutoff over the base color alpha that scales it. A shared image
    // keeps the first masked use.
    let mut cutoffs = vec![0.0f32; model.images.len()];
    let mut ids: HashMap<u32, i32> = HashMap::new();
    let mut order: Vec<u32> = Vec::new();
    let mut slots = Vec::with_capacity(model.meshes.len());

    for mesh in &model.meshes {
        if let Some(albedo) = mesh.textures.albedo
            && mesh.alpha_cutoff > 0.0
            && cutoffs[albedo as usize] == 0.0
        {
            cutoffs[albedo as usize] = mesh.alpha_cutoff / mesh.base_color_factor[3].max(1.0e-6);
        }
        let mut file_ids = [-1i32; 6];
        for (slot, (image, kind)) in mesh
            .textures
            .slots()
            .into_iter()
            .zip(SLOT_KINDS)
            .enumerate()
        {
            let Some(image) = image else { continue };
            match kinds[image as usize] {
                None => kinds[image as usize] = Some(kind),
                Some(chosen) if chosen != kind => eprintln!(
                    "yeschef: {} is used as more than one kind of texture; encoding it for its first use",
                    model.images[image as usize].name
                ),
                Some(_) => {}
            }
            file_ids[slot] = *ids.entry(image).or_insert_with(|| {
                order.push(image);
                order.len() as i32 - 1
            });
        }
        slots.push(file_ids);
    }

    let files = order
        .par_iter()
        .map(|&image| {
            let source = &model.images[image as usize];
            texture::encode(
                &source.rgba,
                kinds[image as usize].expect("a used image has a kind"),
                cutoffs[image as usize],
            )
            .with_context(|| source.name.clone())
        })
        .collect::<Result<Vec<_>>>()?;
    Ok(EncodedTextures {
        files,
        mesh_slots: slots,
    })
}

/// The bytes of the baked model.
fn bake(model: &Model) -> Result<Vec<u8>> {
    let baked: Vec<Baked> = model.meshes.par_iter().map(prepare).collect();
    let instances: Vec<Vec<[f32; 16]>> = model
        .meshes
        .iter()
        .map(|mesh| {
            mesh.instances
                .iter()
                .map(glam::Mat4::to_cols_array)
                .collect()
        })
        .collect();
    let textures = encode_textures(model)?;

    let meshes: Vec<FileMesh> = model
        .meshes
        .iter()
        .zip(&baked)
        .zip(&instances)
        .zip(&textures.mesh_slots)
        .map(|(((mesh, baked), instances), &texture_index)| FileMesh {
            vertices: &baked.vertices,
            indices: &baked.indices,
            clusters: &baked.clusters,
            instances,
            skin: &baked.skin,
            morph: &baked.morph,
            entry: MeshEntry {
                texture_index,
                metallic_factor: mesh.metallic_factor,
                roughness_factor: mesh.roughness_factor,
                clearcoat_factor: mesh.clearcoat_factor,
                clearcoat_roughness_factor: mesh.clearcoat_roughness_factor,
                alpha_mode: mesh.alpha_mode as u32,
                alpha_cutoff: mesh.alpha_cutoff,
                double_sided: u32::from(mesh.double_sided),
                shading: mesh.shading as u32,
                base_color_factor: mesh.base_color_factor,
                diffuse_transmission: mesh.diffuse_transmission,
                emissive_factor: mesh.emissive_factor,
                normal_scale: mesh.normal_scale,
                occlusion_strength: mesh.occlusion_strength,
                uv_transforms: mesh.uv_transforms,
                driver_node: mesh.driver.map_or(NO_DRIVER, |node| node as i32),
                morph_target_count: mesh.morph_weights.len() as u32,
                morph_node: mesh.morph_node.map_or(NO_DRIVER, |node| node as i32),
                morph_weights: morph_weights_at_rest(&mesh.morph_weights),
                ..MeshEntry::default()
            },
        })
        .collect();
    let files: Vec<&[u8]> = textures.files.iter().map(Vec::as_slice).collect();
    let points = model
        .points
        .iter()
        .map(point_entry)
        .collect::<Result<Vec<_>>>()?;
    let lights: Vec<LightEntry> = model.lights.iter().map(light_entry).collect();
    let nodes: Vec<NodeEntry> = model.nodes.iter().map(node_entry).collect();
    let joints: Vec<JointEntry> = model
        .joints
        .iter()
        .map(|joint| JointEntry {
            node: joint.node,
            inverse_bind: joint.inverse_bind,
        })
        .collect();
    let channels: Vec<Vec<FileChannel>> = model
        .animations
        .iter()
        .map(|animation| animation.channels.iter().map(channel_entry).collect())
        .collect();
    let animations = model
        .animations
        .iter()
        .zip(&channels)
        .map(|(animation, channels)| {
            Ok(FileAnimation {
                name: animation_name(&animation.name)?,
                duration: animation.duration,
                channels,
            })
        })
        .collect::<Result<Vec<_>>>()?;
    let world = World {
        collision_positions: &model.collision.positions,
        collision_indices: &model.collision.indices,
        points: &points,
        lights: &lights,
        nodes: &nodes,
        animations: &animations,
        joints: &joints,
    };
    let bytes = container::write(&meshes, &files, &world).map_err(anyhow::Error::msg)?;
    Ok(bytes)
}

/// The weights at rest, padded with zeros to the width of the entry.
fn morph_weights_at_rest(weights: &[f32]) -> [f32; MAX_MORPH_TARGETS] {
    let mut padded = [0.0; MAX_MORPH_TARGETS];
    padded[..weights.len()].copy_from_slice(weights);
    padded
}

fn node_entry(node: &import::Node) -> NodeEntry {
    NodeEntry {
        parent: node.parent.map_or(-1, |parent| parent as i32),
        translation: node.translation,
        rotation: node.rotation,
        scale: node.scale,
    }
}

fn channel_entry(channel: &import::Channel) -> FileChannel<'_> {
    FileChannel {
        entry: ChannelEntry {
            node: channel.node,
            path: channel.path as u32,
            interpolation: channel.interpolation as u32,
            width: channel.width,
            ..ChannelEntry::default()
        },
        times: &channel.times,
        values: &channel.values,
    }
}

fn animation_name(name: &str) -> Result<[u8; ANIMATION_NAME_BYTES]> {
    let bytes = name.as_bytes();
    if bytes.len() > ANIMATION_NAME_BYTES {
        bail!("the animation name {name:?} is longer than {ANIMATION_NAME_BYTES} bytes");
    }
    let mut padded = [0u8; ANIMATION_NAME_BYTES];
    padded[..bytes.len()].copy_from_slice(bytes);
    Ok(padded)
}

fn light_entry(light: &Light) -> LightEntry {
    LightEntry {
        kind: match light.kind {
            LightKind::Point => LIGHT_POINT,
            LightKind::Spot => LIGHT_SPOT,
        },
        color: light.color,
        intensity: light.intensity,
        range: light.range.unwrap_or(0.0),
        inner_cone_angle: light.inner_cone_angle,
        outer_cone_angle: light.outer_cone_angle,
        world: light.world.to_cols_array(),
    }
}

fn point_entry(point: &NamedPoint) -> Result<PointEntry> {
    let name = point.name.as_bytes();
    if name.len() > POINT_NAME_BYTES {
        bail!(
            "the point name {:?} is longer than {POINT_NAME_BYTES} bytes",
            point.name
        );
    }
    let mut padded = [0u8; POINT_NAME_BYTES];
    padded[..name.len()].copy_from_slice(name);
    Ok(PointEntry {
        kind: match point.kind {
            PointKind::Spawn => POINT_SPAWN,
            PointKind::Trigger => POINT_TRIGGER,
        },
        name: padded,
        world: point.world.to_cols_array(),
    })
}

pub fn convert(from: &Path, to: &Path, collision: CollisionSource) -> Result<()> {
    let mut model = import::load(from)?;
    if collision == CollisionSource::Drawn {
        import::add_drawn_collision(&mut model);
    }
    if model.meshes.is_empty() {
        bail!("no meshes imported from {}", from.display());
    }
    let bytes = bake(&model)?;
    write_file(to, &bytes)?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::image::Rgba;
    use bytemuck::pod_read_unaligned as read;
    use yeschef_format::{AssetHeader, TextureEntry};

    /// A flat grid of `size` x `size` quads facing +z, with uv equal to xy.
    fn grid(size: u32) -> Mesh {
        let row = size + 1;
        let vertices = (0..row * row)
            .map(|i| {
                let (x, y) = ((i % row) as f32, (i / row) as f32);
                Vertex {
                    position: [x, y, (x * 0.3).sin() * 0.1],
                    normal: [0.0, 0.0, 1.0],
                    tangent: [0.0; 4],
                    tex_coords: [x / size as f32, y / size as f32],
                    ..Vertex::default()
                }
            })
            .collect();
        let mut indices = Vec::new();
        for y in 0..size {
            for x in 0..size {
                let i = y * row + x;
                indices.extend([i, i + 1, i + row + 1, i, i + row + 1, i + row]);
            }
        }
        Mesh {
            vertices,
            indices,
            needs_tangents: true,
            ..Mesh::default()
        }
    }

    fn entry(bytes: &[u8], mesh: usize) -> MeshEntry {
        let at = size_of::<AssetHeader>() + mesh * size_of::<MeshEntry>();
        read(&bytes[at..at + size_of::<MeshEntry>()])
    }

    fn clusters(bytes: &[u8], entry: &MeshEntry) -> Vec<MeshCluster> {
        (0..entry.cluster_count as usize)
            .map(|c| {
                let at = entry.cluster_offset as usize + c * size_of::<MeshCluster>();
                read(&bytes[at..at + size_of::<MeshCluster>()])
            })
            .collect()
    }

    fn unpack(v: u32) -> [f32; 3] {
        let field = |shift: u32| {
            let raw = ((v >> shift) & 0x3FF) as i32;
            let signed = (raw << 22) >> 22;
            signed as f32 / 511.0
        };
        [field(0), field(10), field(20)]
    }

    #[test]
    fn a_vertex_color_packs_to_four_bytes() {
        assert_eq!(pack_unorm8x4([1.0; 4]), yeschef_format::COLOR_WHITE);
        assert_eq!(pack_unorm8x4([1.0, 0.0, 0.5, 2.0]), 0xFF80_00FF);
        assert_eq!(pack_unorm8x4([-1.0, 0.0, 0.0, 0.0]), 0);
    }

    #[test]
    fn snorm_packing() {
        assert_eq!(pack_snorm_1010102([0.0; 4]), 0);
        // -1 in two bits is 0b11.
        assert_eq!(pack_snorm_1010102([0.0, 0.0, 0.0, -1.0]) >> 30, 3);
        let packed = pack_snorm_1010102([1.0, -1.0, 0.0, 0.0]);
        assert_eq!(unpack(packed), [1.0, -1.0, 0.0]);
    }

    #[test]
    fn collision_and_points_reach_the_file() {
        let model = Model {
            meshes: vec![grid(2)],
            collision: import::CollisionMesh {
                positions: vec![[0.0; 3], [1.0, 0.0, 0.0], [0.0, 1.0, 0.0]],
                indices: vec![0, 1, 2],
            },
            points: vec![NamedPoint {
                kind: PointKind::Trigger,
                name: "door".to_string(),
                world: glam::Mat4::from_translation(glam::Vec3::new(1.0, 2.0, 3.0)),
            }],
            ..Model::default()
        };
        let bytes = bake(&model).unwrap();
        let header: AssetHeader = read(&bytes[..size_of::<AssetHeader>()]);
        assert_eq!((header.point_count, header.collision_index_count), (1, 3));
        let at = size_of::<AssetHeader>() + size_of::<MeshEntry>();
        let point: PointEntry = read(&bytes[at..at + size_of::<PointEntry>()]);
        assert_eq!(point.kind, POINT_TRIGGER);
        assert_eq!(&point.name[..5], b"door\0");
        assert_eq!(point.world[12..15], [1.0, 2.0, 3.0]);
    }

    #[test]
    fn lights_reach_the_file() {
        let model = Model {
            meshes: vec![grid(2)],
            points: vec![NamedPoint {
                kind: PointKind::Spawn,
                name: "start".to_string(),
                world: glam::Mat4::IDENTITY,
            }],
            lights: vec![Light {
                kind: LightKind::Spot,
                color: [1.0, 0.5, 0.25],
                intensity: 40.0,
                range: None,
                inner_cone_angle: 0.1,
                outer_cone_angle: 0.5,
                world: glam::Mat4::from_translation(glam::Vec3::new(4.0, 5.0, 6.0)),
            }],
            ..Model::default()
        };
        let bytes = bake(&model).unwrap();
        let header: AssetHeader = read(&bytes[..size_of::<AssetHeader>()]);
        assert_eq!((header.point_count, header.light_count), (1, 1));
        let at = size_of::<AssetHeader>() + size_of::<MeshEntry>() + size_of::<PointEntry>();
        let light: LightEntry = read(&bytes[at..at + size_of::<LightEntry>()]);
        assert_eq!(light.kind, LIGHT_SPOT);
        assert_eq!(light.color, [1.0, 0.5, 0.25]);
        assert_eq!((light.intensity, light.range), (40.0, 0.0));
        assert_eq!((light.inner_cone_angle, light.outer_cone_angle), (0.1, 0.5));
        assert_eq!(light.world[12..15], [4.0, 5.0, 6.0]);
    }

    #[test]
    fn material_factors_reach_the_file() {
        let mut mesh = grid(2);
        mesh.emissive_factor = [2.0, 1.0, 0.0];
        mesh.normal_scale = 0.5;
        mesh.occlusion_strength = 0.25;
        let model = Model {
            meshes: vec![mesh],
            ..Model::default()
        };
        let bytes = bake(&model).unwrap();
        let entry = entry(&bytes, 0);
        assert_eq!(entry.emissive_factor, [2.0, 1.0, 0.0]);
        assert_eq!((entry.normal_scale, entry.occlusion_strength), (0.5, 0.25));
    }

    #[test]
    fn a_long_point_name_is_an_error() {
        let model = Model {
            meshes: vec![grid(2)],
            points: vec![NamedPoint {
                kind: PointKind::Spawn,
                name: "n".repeat(POINT_NAME_BYTES + 1),
                world: glam::Mat4::IDENTITY,
            }],
            ..Model::default()
        };
        assert!(bake(&model).is_err());
    }

    #[test]
    fn a_grid_gets_tangents_and_a_cluster_hierarchy() {
        let model = Model {
            meshes: vec![grid(40)],
            ..Model::default()
        };
        let bytes = bake(&model).unwrap();
        let entry = entry(&bytes, 0);
        let clusters = clusters(&bytes, &entry);

        // 3200 triangles do not fit in one cluster, so the hierarchy has
        // coarser levels.
        assert!(clusters.iter().any(|c| c.depth > 0));
        let lod0: u32 = clusters
            .iter()
            .filter(|c| c.depth == 0)
            .map(|c| c.index_count)
            .sum();
        assert_eq!(lod0, 3200 * 3);
        // The LOD0 clusters come first and cover the start of the indices.
        let mut next = 0;
        for cluster in clusters.iter().take_while(|c| c.depth == 0) {
            assert_eq!(cluster.first_index, next);
            next += cluster.index_count;
        }
        assert_eq!(next, lod0);
        assert!(
            clusters
                .iter()
                .all(|c| c.first_index + c.index_count <= entry.index_count)
        );

        // The grid is welded back to its 41 x 41 vertices.
        assert!(entry.vertex_count <= 41 * 41);
        // uv equals xy, so the tangent points along +x with a positive sign.
        let at = entry.vertex_offset as usize;
        let vertex: PackedVertex = read(&bytes[at..at + size_of::<PackedVertex>()]);
        let [x, y, z] = unpack(vertex.tangent);
        assert!(x > 0.99 && y.abs() < 0.05 && z.abs() < 0.05, "{x} {y} {z}");
        assert_eq!(vertex.tangent >> 30, 1);
        assert_eq!(unpack(vertex.normal)[2], 1.0);
    }

    #[test]
    fn textures_are_shared_and_ordered_by_first_use() {
        let image = |name: &str| import::Image {
            name: name.to_string(),
            rgba: Rgba {
                width: 8,
                height: 8,
                pixels: [200, 100, 50, 255].repeat(64),
            },
        };
        let mut first = grid(2);
        first.textures.normal = Some(1);
        first.textures.albedo = Some(0);
        let mut second = grid(2);
        second.textures.albedo = Some(0);
        second.alpha_mode = AlphaMode::Mask;
        second.alpha_cutoff = 0.5;
        let model = Model {
            images: vec![image("albedo"), image("normal")],
            meshes: vec![first, second],
            ..Model::default()
        };
        let bytes = bake(&model).unwrap();

        let header: AssetHeader = read(&bytes[..size_of::<AssetHeader>()]);
        assert_eq!((header.mesh_count, header.texture_count), (2, 2));
        // The albedo is the first slot, so it is texture 0 for both meshes.
        assert_eq!(entry(&bytes, 0).texture_index, [0, 1, -1, -1, -1, -1]);
        assert_eq!(entry(&bytes, 1).texture_index, [0, -1, -1, -1, -1, -1]);
        let textures_at = size_of::<AssetHeader>() + 2 * size_of::<MeshEntry>();
        for i in 0..2 {
            let at = textures_at + i * size_of::<TextureEntry>();
            let texture: TextureEntry = read(&bytes[at..at + size_of::<TextureEntry>()]);
            assert_eq!(&bytes[texture.offset as usize + 1..][..3], b"KTX");
        }
    }

    #[test]
    fn no_meshes_is_an_error() {
        let dir = tempfile::tempdir().unwrap();
        let from = dir.path().join("a.gltf");
        std::fs::write(&from, r#"{"asset":{"version":"2.0"}}"#).unwrap();
        let error = convert(
            &from,
            &dir.path().join("a.spnga"),
            CollisionSource::Authored,
        )
        .unwrap_err();
        assert!(error.to_string().contains("no meshes"));
    }

    #[test]
    fn weights_pack_to_bytes_that_add_up_to_255() {
        assert_eq!(pack_weights([0.0; 4]), 0);
        assert_eq!(pack_weights([1.0, 0.0, 0.0, 0.0]), 255);
        // Thirds round to 85, 85 and 85, and the sum is exact.
        let packed = pack_weights([1.0, 1.0, 1.0, 0.0]);
        let bytes = packed.to_le_bytes();
        assert_eq!(bytes.iter().map(|&b| u32::from(b)).sum::<u32>(), 255);
        // Four equal weights round to 64 each, which is 256: one byte gives.
        let bytes = pack_weights([0.25; 4]).to_le_bytes();
        assert_eq!(bytes.iter().map(|&b| u32::from(b)).sum::<u32>(), 255);
        // Weights that need scaling.
        assert_eq!(pack_weights([2.0, 0.0, 0.0, 0.0]), 255);
    }

    #[test]
    fn a_skinned_mesh_keeps_its_vertices_apart_and_has_no_lod() {
        // Two vertices at the same place and the same normal, with different
        // weights, must not weld into one.
        let at = |weights: [f32; 4]| Vertex {
            position: [0.0, 0.0, 0.0],
            normal: [0.0, 0.0, 1.0],
            weights,
            ..Vertex::default()
        };
        let mut mesh = grid(40);
        mesh.vertices[0] = at([1.0, 0.0, 0.0, 0.0]);
        mesh.vertices[1] = at([0.0, 1.0, 0.0, 0.0]);
        mesh.vertices[1].joints = [1, 0, 0, 0];
        mesh.skinned = true;
        let model = Model {
            meshes: vec![mesh],
            ..Model::default()
        };
        let bytes = bake(&model).unwrap();
        let entry = entry(&bytes, 0);

        // One LOD0 range, though 3200 triangles would have a hierarchy.
        assert_eq!(entry.cluster_count, 1);
        assert_ne!(entry.skin_offset, 0);
        let skin: Vec<SkinVertex> = (0..entry.vertex_count as usize)
            .map(|i| {
                let at = entry.skin_offset as usize + i * size_of::<SkinVertex>();
                read(&bytes[at..at + size_of::<SkinVertex>()])
            })
            .collect();
        assert!(skin.iter().any(|v| v.weights == 255 && v.joints[0] == 0));
        assert!(
            skin.iter()
                .any(|v| v.weights == 255 << 8 && v.joints[0] == 1)
        );
        assert!(skin.iter().any(|v| v.weights == 0));
    }

    #[test]
    fn a_morphing_mesh_keeps_its_vertices_apart_and_has_no_lod() {
        // Two vertices at the same place and the same normal, with different
        // offsets, must not weld into one.
        let at = |lift: f32| {
            let mut vertex = Vertex {
                position: [0.0, 0.0, 0.0],
                normal: [0.0, 0.0, 1.0],
                ..Vertex::default()
            };
            vertex.morph[1].position = [0.0, lift, 0.0];
            vertex
        };
        let mut mesh = grid(40);
        mesh.vertices[0] = at(1.0);
        mesh.vertices[1] = at(2.0);
        mesh.morph_node = Some(3);
        mesh.morph_weights = vec![0.0, 0.5];
        let model = Model {
            meshes: vec![mesh],
            ..Model::default()
        };
        let bytes = bake(&model).unwrap();
        let entry = entry(&bytes, 0);

        assert_eq!(entry.cluster_count, 1);
        assert_eq!(entry.morph_target_count, 2);
        assert_eq!(entry.morph_node, 3);
        assert_eq!(entry.morph_weights[..3], [0.0, 0.5, 0.0]);
        assert_ne!(entry.morph_offset, 0);
        let morph: Vec<MorphDelta> = (0..entry.vertex_count as usize * 2)
            .map(|i| {
                let at = entry.morph_offset as usize + i * size_of::<MorphDelta>();
                read(&bytes[at..at + size_of::<MorphDelta>()])
            })
            .collect();
        // The second target of a vertex is its second delta.
        let lifts: Vec<f32> = morph.chunks(2).map(|v| v[1].position[1]).collect();
        assert!(lifts.contains(&1.0));
        assert!(lifts.contains(&2.0));
    }

    #[test]
    fn a_mesh_that_no_channel_morphs_has_no_morph_table() {
        let model = Model {
            meshes: vec![grid(2)],
            ..Model::default()
        };
        let bytes = bake(&model).unwrap();
        let entry = entry(&bytes, 0);
        assert_eq!(entry.morph_offset, 0);
        assert_eq!(entry.morph_node, NO_DRIVER);
    }

    #[test]
    fn a_mesh_with_no_skin_has_no_skin_table() {
        let model = Model {
            meshes: vec![grid(2)],
            ..Model::default()
        };
        let bytes = bake(&model).unwrap();
        assert_eq!(entry(&bytes, 0).skin_offset, 0);
    }
}
